#include "image_cache.h"

#define STB_IMAGE_IMPLEMENTATION
// No thread_local: the Wii U's RPX format has no thread-local storage, and
// elf2rpl rejects the TLS relocations stb_image otherwise generates
// ("Unsupported relocation type 70/72"). Only the image worker thread
// decodes, so stb's per-thread error state isn't needed.
#define STBI_NO_THREAD_LOCALS
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include <stb/stb_image.h>

#include "ui/theme_core.h"

#include <algorithm>

// Frames a queued request may wait without being asked for again before
// it's dropped (it scrolled off screen); it's re-queued if it comes back.
static const uint64_t STALE_FRAMES = 30;
ImageCache::ImageCache(Backend backend, size_t maxTextures, int maxSide)
    : backend_(std::move(backend)), maxTextures_(maxTextures), maxSide_(maxSide > 0 ? maxSide : kDefaultMaxSide),
      worker_([this] { workerLoop(); }) {}

ImageCache::~ImageCache() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    worker_.join();
    for (auto& kv : entries_) {
        if (kv.second.state == State::Ready && kv.second.tex && backend_.release) backend_.release(kv.second.tex);
    }
}

ImageCache::Handle ImageCache::get(const std::string& path, int maxW, int maxH, float* aspect) {
    if (path.empty()) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(path);
    if (it == entries_.end()) {
        Entry e;
        e.maxW = maxW;
        e.maxH = maxH;
        e.lastUsed = frame_;
        e.queuedAt = frame_;
        entries_.emplace(path, std::move(e));
        wake_.notify_one();
        return 0;
    }
    Entry& e = it->second;
    e.lastUsed = frame_;
    if (e.state == State::Ready) {
        if (aspect && e.height > 0) *aspect = (float)e.width / (float)e.height;
        return e.tex;
    }
    return 0;
}

ImageCache::Handle ImageCache::getBlurred(const std::string& path, int size, float* aspect) {
    if (path.empty()) return 0;
    const std::string key = path + "#blur" + std::to_string(size);
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        Entry e;
        e.maxW = size;
        e.maxH = size;
        e.source = path;
        e.blurRadius = std::max(2, size / 16);
        e.lastUsed = frame_;
        e.queuedAt = frame_;
        entries_.emplace(key, std::move(e));
        wake_.notify_one();
        return 0;
    }
    Entry& e = it->second;
    e.lastUsed = frame_;
    if (e.state == State::Ready) {
        if (aspect && e.height > 0) *aspect = (float)e.width / (float)e.height;
        return e.tex;
    }
    return 0;
}

void ImageCache::blur(std::vector<uint8_t>& rgba, int w, int h, int radius) {
    if (w <= 0 || h <= 0 || radius <= 0 || rgba.size() < (size_t)w * (size_t)h * 4) return;
    std::vector<uint8_t> tmp(rgba.size(), 255);
    std::vector<uint32_t> prefix((size_t)std::max(w, h) + 1);
    // One pass of a box blur along rows or columns, with running sums (cost independent of the radius). Near an edge the
    // window shrinks, so the edge pixels keep their own colour instead of fading to black.
    auto pass = [&](const uint8_t* src, uint8_t* dst, bool horizontal) {
        const int len = horizontal ? w : h, lines = horizontal ? h : w;
        for (int c = 0; c < 3; c++) {
            for (int l = 0; l < lines; l++) {
                auto at = [&](int i) { return horizontal ? ((size_t)l * w + i) * 4 + c : ((size_t)i * w + l) * 4 + c; };
                prefix[0] = 0;
                for (int i = 0; i < len; i++) prefix[(size_t)i + 1] = prefix[(size_t)i] + src[at(i)];
                for (int i = 0; i < len; i++) {
                    const int a = std::max(0, i - radius), b = std::min(len - 1, i + radius);
                    const uint32_t n = (uint32_t)(b - a + 1);
                    dst[at(i)] = (uint8_t)((prefix[(size_t)b + 1] - prefix[(size_t)a] + n / 2) / n); // (rounded: no slow darkening)
                }
            }
        }
    };
    for (int k = 0; k < 3; k++) { // three box passes approximate a gaussian
        pass(rgba.data(), tmp.data(), true);
        pass(tmp.data(), rgba.data(), false);
    }
    for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
}

ImageCache::ColourState ImageCache::dominantColour(const std::string& path, int maxW, int maxH, uint32_t& rgb) {
    if (path.empty()) return ColourState::None;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(path);
    if (it == entries_.end()) {
        Entry e;
        e.maxW = maxW;
        e.maxH = maxH;
        e.lastUsed = frame_;
        e.queuedAt = frame_;
        entries_.emplace(path, std::move(e));
        wake_.notify_one();
        return ColourState::Pending;
    }
    Entry& e = it->second;
    e.lastUsed = frame_;
    if (e.state == State::Failed) return ColourState::None;
    if (e.state == State::Queued || e.state == State::Loading) return ColourState::Pending;
    if (!e.hasColour) return ColourState::None;
    rgb = e.colour;
    return ColourState::Ready;
}

void ImageCache::pump(int maxUploads) {
    std::unique_lock<std::mutex> lock(mutex_);

    // Upload finished decodes, most recently wanted first (most likely
    // on screen).
    std::vector<std::pair<uint64_t, std::string>> decoded;
    for (auto& kv : entries_) {
        if (kv.second.state == State::Decoded) decoded.emplace_back(kv.second.lastUsed, kv.first);
    }
    std::sort(decoded.begin(), decoded.end(),
              [](const std::pair<uint64_t, std::string>& a, const std::pair<uint64_t, std::string>& b) {
                  return a.first > b.first;
              });
    int uploads = 0;
    for (const auto& d : decoded) {
        if (uploads >= maxUploads) break;
        auto it = entries_.find(d.second);
        if (it == entries_.end() || it->second.state != State::Decoded) continue;
        std::vector<uint8_t> pixels;
        pixels.swap(it->second.pixels);
        const int w = it->second.width, h = it->second.height;
        lock.unlock();
        Handle tex = backend_.upload ? backend_.upload(pixels.data(), w, h) : 0;
        lock.lock();
        it = entries_.find(d.second); // only this thread erases, but be safe
        if (it == entries_.end()) {
            if (tex && backend_.release) backend_.release(tex);
            continue;
        }
        it->second.tex = tex;
        it->second.state = tex ? State::Ready : State::Failed;
        uploads++;
    }

    // Drop queued requests nobody has asked for lately.
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->second.state == State::Queued && frame_ - it->second.lastUsed > STALE_FRAMES) {
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }

    // Evict least-recently-used textures beyond the limit -- never one
    // drawn this frame.
    size_t ready = 0;
    for (auto& kv : entries_) if (kv.second.state == State::Ready) ready++;
    while (ready > maxTextures_) {
        auto victim = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.state != State::Ready || it->second.lastUsed >= frame_) continue;
            if (victim == entries_.end() || it->second.lastUsed < victim->second.lastUsed) victim = it;
        }
        if (victim == entries_.end()) break;
        Handle tex = victim->second.tex;
        entries_.erase(victim);
        ready--;
        if (tex && backend_.release) backend_.release(tex);
    }

    frame_++;
}

size_t ImageCache::textureCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t n = 0;
    for (auto& kv : entries_) if (kv.second.state == State::Ready) n++;
    return n;
}

size_t ImageCache::pendingCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t n = 0;
    for (auto& kv : entries_) {
        if (kv.second.state == State::Queued || kv.second.state == State::Loading ||
            kv.second.state == State::Decoded) n++;
    }
    return n;
}

void ImageCache::workerLoop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        // Most recently requested first: that's what's on screen now.
        auto pick = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.state != State::Queued) continue;
            if (pick == entries_.end() || it->second.lastUsed > pick->second.lastUsed ||
                (it->second.lastUsed == pick->second.lastUsed && it->second.queuedAt > pick->second.queuedAt)) {
                pick = it;
            }
        }
        if (pick == entries_.end()) {
            wake_.wait(lock);
            continue;
        }
        const std::string path = pick->first;
        const std::string fetchPath = pick->second.source.empty() ? path : pick->second.source;
        const int maxW = pick->second.maxW, maxH = pick->second.maxH, blurRadius = pick->second.blurRadius;
        pick->second.state = State::Loading;
        lock.unlock();

        std::string bytes;
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        bool ok = backend_.fetch && backend_.fetch(fetchPath, bytes) && decode(bytes, maxW, maxH, rgba, w, h, maxSide_);
        if (ok && blurRadius > 0) blur(rgba, w, h, blurRadius); // (a small picture: well under a millisecond of work)
        // The dominant colour, from the pixels we already have (a coarse grid: a few thousand samples), here on
        // the worker so the render loop never pays for it.
        bool hasColour = false;
        uint32_t colour = 0;
        if (ok) {
            ui::theme::Rgb8 dom{};
            if (ui::theme::dominantColour(rgba.data(), w, h, dom)) {
                hasColour = true;
                colour = ((uint32_t)dom.r << 16) | ((uint32_t)dom.g << 8) | dom.b;
            }
        }

        lock.lock();
        auto it = entries_.find(path);
        if (it == entries_.end()) continue;
        if (ok) {
            it->second.hasColour = hasColour;
            it->second.colour = colour;
            it->second.pixels.swap(rgba);
            it->second.width = w;
            it->second.height = h;
            it->second.state = State::Decoded;
        } else {
            it->second.state = State::Failed; // no retry this session
        }
    }
}

bool ImageCache::decode(const std::string& bytes, int maxW, int maxH, std::vector<uint8_t>& rgba,
                        int& width, int& height, int maxSide) {
    int w = 0, h = 0, comp = 0;
    unsigned char* src = stbi_load_from_memory((const stbi_uc*)bytes.data(), (int)bytes.size(), &w, &h, &comp, 4);
    if (!src || w <= 0 || h <= 0) {
        if (src) stbi_image_free(src);
        return false;
    }
    maxW = std::min(maxW > 0 ? maxW : maxSide, maxSide); // longest side kept, whatever the caller asks for
    maxH = std::min(maxH > 0 ? maxH : maxSide, maxSide);
    double scale = std::min(1.0, std::min((double)maxW / w, (double)maxH / h));
    int dw = std::max(1, (int)(w * scale + 0.5)), dh = std::max(1, (int)(h * scale + 0.5));
    rgba.assign((size_t)dw * dh * 4, 0);
    if (dw == w && dh == h) {
        std::copy(src, src + (size_t)w * h * 4, rgba.begin());
    } else {
        // Box filter: average every source pixel that lands in each target pixel.
        for (int y = 0; y < dh; y++) {
            int y0 = y * h / dh, y1 = std::max(y0 + 1, (y + 1) * h / dh);
            for (int x = 0; x < dw; x++) {
                int x0 = x * w / dw, x1 = std::max(x0 + 1, (x + 1) * w / dw);
                unsigned sum[4] = {0, 0, 0, 0};
                for (int sy = y0; sy < y1; sy++)
                    for (int sx = x0; sx < x1; sx++)
                        for (int c = 0; c < 4; c++) sum[c] += src[((size_t)sy * w + sx) * 4 + c];
                unsigned n = (unsigned)((y1 - y0) * (x1 - x0));
                for (int c = 0; c < 4; c++) rgba[((size_t)y * dw + x) * 4 + c] = (uint8_t)(sum[c] / n);
            }
        }
    }
    stbi_image_free(src);
    width = dw;
    height = dh;
    return true;
}
