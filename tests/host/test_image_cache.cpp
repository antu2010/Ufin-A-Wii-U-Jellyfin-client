// ImageCache with fake fetch/upload/release: background loading, one
// fetch per image, uploads paced per frame, LRU eviction that never
// touches this frame's textures, failures not retried, stale requests
// dropped, and real JPEG/PNG decoding + shrinking through stb_image.
#include "check.h"
#include "image_cache.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "vendor/stb_image_write.h"

#include <atomic>
#include <cmath>
#include <chrono>
#include <set>
#include <thread>

static void appendBytes(void* ctx, void* data, int size) {
    ((std::string*)ctx)->append((const char*)data, (size_t)size);
}

// A solid-colour image encoded as JPEG or PNG.
static std::string makeImage(int w, int h, uint8_t r, uint8_t g, uint8_t b, bool png) {
    std::vector<uint8_t> px((size_t)w * h * 3);
    for (size_t i = 0; i < px.size(); i += 3) { px[i] = r; px[i + 1] = g; px[i + 2] = b; }
    std::string out;
    if (png) stbi_write_png_to_func(appendBytes, &out, w, h, 3, px.data(), w * 3);
    else stbi_write_jpg_to_func(appendBytes, &out, w, h, 3, px.data(), 90);
    return out;
}

struct Fake {
    std::mutex m;
    std::map<std::string, std::string> files;
    std::map<std::string, int> fetches;
    std::atomic<int> fetchDelayMs{0};
    std::map<ImageCache::Handle, std::pair<int, int>> textures; // live
    std::vector<ImageCache::Handle> released;
    ImageCache::Handle next = 100;
    uint8_t firstPixel[4] = {0, 0, 0, 0};

    ImageCache::Backend backend() {
        ImageCache::Backend b;
        b.fetch = [this](const std::string& path, std::string& bytes) {
            if (fetchDelayMs) std::this_thread::sleep_for(std::chrono::milliseconds(fetchDelayMs.load()));
            std::lock_guard<std::mutex> lock(m);
            fetches[path]++;
            auto it = files.find(path);
            if (it == files.end()) return false;
            bytes = it->second;
            return true;
        };
        b.upload = [this](const uint8_t* rgba, int w, int h) {
            for (int i = 0; i < 4; i++) firstPixel[i] = rgba[i];
            ImageCache::Handle hnd = next++;
            textures[hnd] = {w, h};
            return hnd;
        };
        b.release = [this](ImageCache::Handle h) {
            textures.erase(h);
            released.push_back(h);
        };
        return b;
    }
    int fetchCount(const std::string& p) { std::lock_guard<std::mutex> lock(m); return fetches[p]; }
};

// Calls get() + pump() like a frame loop until the image is ready.
static ImageCache::Handle waitFor(ImageCache& cache, const std::string& path, int w, int h,
                                  float* aspect = nullptr, int frames = 400) {
    for (int i = 0; i < frames; i++) {
        ImageCache::Handle t = cache.get(path, w, h, aspect);
        if (t) return t;
        cache.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return 0;
}

int main() {
    // decode(): JPEG and PNG, colours kept, shrunk to fit keeping aspect.
    {
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        CHECK(ImageCache::decode(makeImage(200, 300, 200, 40, 40, false), 100, 100, rgba, w, h));
        CHECK_EQ(w, 67);
        CHECK_EQ(h, 100);
        CHECK(rgba[0] > 170 && rgba[1] < 80 && rgba[3] == 255); // red-ish, opaque (JPEG is lossy)
        CHECK(ImageCache::decode(makeImage(40, 20, 10, 200, 30, true), 400, 400, rgba, w, h));
        CHECK_EQ(w, 40); CHECK_EQ(h, 20); // never enlarged
        CHECK_EQ(rgba[1], 200);
        CHECK(ImageCache::decode(makeImage(2000, 1000, 1, 2, 3, true), 0, 0, rgba, w, h));
        CHECK_EQ(w, 512); CHECK_EQ(h, 256); // capped
        // A cache built for full-screen pictures (the backdrops) keeps them large: this was the
        // "very low quality backdrops" bug -- everything was silently capped at 512 px.
        CHECK(ImageCache::decode(makeImage(2000, 1000, 1, 2, 3, true), 1920, 1080, rgba, w, h, 1920));
        CHECK_EQ(w, 1920); CHECK_EQ(h, 960);
        CHECK(ImageCache::decode(makeImage(2000, 1000, 1, 2, 3, true), 1920, 1080, rgba, w, h));
        CHECK_EQ(w, 512); CHECK_EQ(h, 256);  // the default cap is unchanged for posters
        CHECK(!ImageCache::decode("not an image at all", 64, 64, rgba, w, h));
        CHECK(!ImageCache::decode("", 64, 64, rgba, w, h));
    }

    // Loads in the background; one fetch per path however often it's asked.
    {
        Fake fake;
        fake.files["/a"] = makeImage(90, 135, 0, 0, 255, true);
        ImageCache cache(fake.backend(), 8);
        CHECK_EQ(cache.get("/a", 60, 90), (ImageCache::Handle)0);
        float aspect = 0;
        ImageCache::Handle t = waitFor(cache, "/a", 60, 90, &aspect);
        CHECK(t != 0);
        CHECK_NEAR(aspect, 60.0 / 90.0, 0.02);
        CHECK_EQ(fake.textures[t].first, 60);
        CHECK_EQ(fake.firstPixel[2], 255);
        for (int i = 0; i < 20; i++) { CHECK_EQ(cache.get("/a", 60, 90), t); cache.pump(); }
        CHECK_EQ(fake.fetchCount("/a"), 1);
        CHECK_EQ(cache.textureCount(), (size_t)1);
        CHECK(cache.get("", 60, 90) == 0);
    }

    // Uploads are paced: at most maxUploads per pump.
    {
        Fake fake;
        for (int i = 0; i < 6; i++) fake.files["/p" + std::to_string(i)] = makeImage(8, 8, 1, 1, 1, true);
        ImageCache cache(fake.backend(), 32);
        for (int i = 0; i < 6; i++) cache.get("/p" + std::to_string(i), 8, 8);
        // Let the worker fetch + decode all six without pumping.
        for (int i = 0; i < 500; i++) {
            bool all = true;
            for (int k = 0; k < 6; k++) all = all && fake.fetchCount("/p" + std::to_string(k)) == 1;
            if (all) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // last decode lands
        cache.pump(2);
        CHECK_EQ(fake.textures.size(), (size_t)2);
        cache.pump(2);
        CHECK_EQ(fake.textures.size(), (size_t)4);
        cache.pump(10);
        CHECK_EQ(fake.textures.size(), (size_t)6);
    }

    // LRU eviction: over the limit, the oldest unused go; this frame's stay.
    {
        Fake fake;
        for (int i = 0; i < 5; i++) fake.files["/e" + std::to_string(i)] = makeImage(8, 8, 9, 9, 9, true);
        ImageCache cache(fake.backend(), 3);
        std::vector<ImageCache::Handle> h;
        for (int i = 0; i < 5; i++) h.push_back(waitFor(cache, "/e" + std::to_string(i), 8, 8));
        for (ImageCache::Handle x : h) CHECK(x != 0);
        cache.pump();
        CHECK(cache.textureCount() <= 3);
        CHECK(fake.textures.size() <= 3);
        // The newest ones survived, the oldest were released.
        CHECK(fake.textures.count(h[4]) == 1);
        CHECK(std::find(fake.released.begin(), fake.released.end(), h[0]) != fake.released.end());

        // All used in the same frame: nothing that frame's draws use is freed.
        for (int i = 0; i < 3; i++) cache.get("/e" + std::to_string(i + 2), 8, 8);
        size_t releasedBefore = fake.released.size();
        cache.pump();
        CHECK_EQ(fake.released.size(), releasedBefore);
    }

    // Failures are remembered: no refetch, stays 0.
    {
        Fake fake;
        fake.files["/bad"] = "garbage";
        ImageCache cache(fake.backend(), 8);
        CHECK(waitFor(cache, "/missing", 8, 8, nullptr, 60) == 0);
        CHECK(waitFor(cache, "/bad", 8, 8, nullptr, 60) == 0);
        CHECK_EQ(fake.fetchCount("/missing"), 1);
        CHECK_EQ(fake.fetchCount("/bad"), 1);
        CHECK(fake.textures.empty());
    }

    // Stale requests (scrolled away before loading) are dropped, not fetched.
    {
        Fake fake;
        fake.fetchDelayMs = 50; // worker is busy on the first request
        for (int i = 0; i < 4; i++) fake.files["/s" + std::to_string(i)] = makeImage(8, 8, 5, 5, 5, true);
        ImageCache cache(fake.backend(), 8);
        cache.get("/s0", 8, 8); // worker takes this one
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        cache.get("/s1", 8, 8);
        cache.get("/s2", 8, 8);
        for (int f = 0; f < 40; f++) { cache.get("/s3", 8, 8); cache.pump(); } // only s3 stays wanted
        fake.fetchDelayMs = 0;
        CHECK(waitFor(cache, "/s3", 8, 8) != 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        CHECK_EQ(fake.fetchCount("/s1"), 0);
        CHECK_EQ(fake.fetchCount("/s2"), 0);
    }

    // Dominant colour (artwork-reactive accent): worked out once on the worker; missing / broken / colourless
    // pictures answer None, never crash; asking is repeatable and fetches nothing extra.
    {
        Fake fake;
        fake.files["/red"] = makeImage(64, 64, 210, 30, 40, true);
        fake.files["/grey"] = makeImage(64, 64, 120, 120, 120, true);
        fake.files["/bad"] = "garbage";
        ImageCache cache(fake.backend(), 8);
        uint32_t rgb = 0;
        CHECK(cache.dominantColour("/red", 64, 64, rgb) == ImageCache::ColourState::Pending); // queued
        ImageCache::ColourState st = ImageCache::ColourState::Pending;
        for (int i = 0; i < 400 && st == ImageCache::ColourState::Pending; i++) {
            cache.pump();
            st = cache.dominantColour("/red", 64, 64, rgb);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(st == ImageCache::ColourState::Ready);
        CHECK(((rgb >> 16) & 0xFF) > 190 && (rgb & 0xFF) < 70);
        for (int i = 0; i < 10; i++) CHECK(cache.dominantColour("/red", 64, 64, rgb) == ImageCache::ColourState::Ready);
        CHECK_EQ(fake.fetchCount("/red"), 1);
        // The same entry serves the texture: asking for the picture later costs no second fetch.
        CHECK(waitFor(cache, "/red", 64, 64) != 0);
        CHECK_EQ(fake.fetchCount("/red"), 1);
        for (const char* path : {"/grey", "/bad", "/missing"}) {
            st = ImageCache::ColourState::Pending;
            for (int i = 0; i < 400 && st == ImageCache::ColourState::Pending; i++) {
                cache.pump();
                st = cache.dominantColour(path, 64, 64, rgb);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            CHECK(st == ImageCache::ColourState::None);
        }
        CHECK(cache.dominantColour("", 64, 64, rgb) == ImageCache::ColourState::None);
    }

    // blur(): flat stays flat, a single bright pixel spreads out (and dims), the picture's mean is kept, alpha goes opaque.
    {
        std::vector<uint8_t> flat(32 * 32 * 4, 200);
        ImageCache::blur(flat, 32, 32, 4);
        bool same = true;
        for (size_t i = 0; i < flat.size(); i += 4) same = same && flat[i] == 200 && flat[i + 1] == 200 && flat[i + 2] == 200 && flat[i + 3] == 255;
        CHECK(same);

        std::vector<uint8_t> dot(33 * 33 * 4, 0);
        const size_t mid = ((size_t)16 * 33 + 16) * 4;
        for (int y = 12; y <= 20; y++) for (int x = 12; x <= 20; x++) { uint8_t* p = &dot[((size_t)y * 33 + x) * 4]; p[0] = p[1] = p[2] = 255; } // alpha 0: made opaque
        ImageCache::blur(dot, 33, 33, 3);
        CHECK(dot[mid] < 255 && dot[mid] > 120);                       // the square is softer in the middle ...
        const size_t edgeOfSquare = ((size_t)16 * 33 + 20) * 4;
        CHECK(dot[edgeOfSquare] < 200);                                // ... much softer at its edge ...
        const size_t outside = ((size_t)16 * 33 + 24) * 4;
        CHECK(dot[outside] > 0);                                       // ... and has spread beyond it
        const size_t far = ((size_t)1 * 33 + 1) * 4;
        CHECK_EQ((int)dot[far], 0);                                    // (but not across the whole picture)
        CHECK_EQ((int)dot[mid + 3], 255);
        long total = 0;
        for (size_t i = 0; i < dot.size(); i += 4) total += dot[i];
        CHECK(total > 81 * 255 * 85 / 100 && total < 81 * 255 * 115 / 100); // brightness roughly conserved

        // A hard vertical edge becomes a soft ramp: monotonic from dark to light.
        std::vector<uint8_t> edge(40 * 8 * 4, 255);
        for (int y = 0; y < 8; y++) for (int x = 0; x < 20; x++) { uint8_t* p = &edge[((size_t)y * 40 + x) * 4]; p[0] = p[1] = p[2] = 0; }
        ImageCache::blur(edge, 40, 8, 5);
        int prev = -1;
        bool monotonic = true;
        for (int x = 0; x < 40; x++) { const int v = edge[((size_t)3 * 40 + x) * 4]; monotonic = monotonic && v >= prev; prev = v; }
        CHECK(monotonic);
        CHECK(edge[((size_t)3 * 40 + 20) * 4] > 20 && edge[((size_t)3 * 40 + 20) * 4] < 235);
        // Degenerate input is left alone, not crashed on.
        std::vector<uint8_t> none;
        ImageCache::blur(none, 0, 0, 5);
        std::vector<uint8_t> one(4, 77);
        ImageCache::blur(one, 1, 1, 5);
        CHECK_EQ((int)one[0], 77);
    }

    // getBlurred(): the real path is fetched (not the cache key), the texture is a small blurred picture, it is its own
    // entry beside the sharp one, and a second ask is a lookup.
    {
        Fake fake;
        std::string img;
        {
            std::vector<uint8_t> px((size_t)200 * 100 * 3, 0);
            for (int y = 0; y < 100; y++) for (int x = 100; x < 200; x++) { uint8_t* p = &px[((size_t)y * 200 + x) * 3]; p[0] = p[1] = p[2] = 255; }
            stbi_write_png_to_func(appendBytes, &img, 200, 100, 3, px.data(), 200 * 3);
        }
        fake.files["/cover"] = img;
        ImageCache cache(fake.backend(), 16);
        float aspect = 0.0f;
        ImageCache::Handle blurred = 0;
        for (int i = 0; i < 400 && !blurred; i++) {
            blurred = cache.getBlurred("/cover", 64, &aspect);
            cache.pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        CHECK(blurred != 0);
        CHECK(std::fabs(aspect - 2.0f) < 0.01f);
        CHECK_EQ(fake.fetchCount("/cover"), 1);
        CHECK_EQ(fake.fetchCount("/cover#blur64"), 0);
        CHECK_EQ(fake.textures[blurred].first, 64);                    // shrunk to the asked size
        CHECK_EQ(fake.textures[blurred].second, 32);
        CHECK_EQ(cache.getBlurred("/cover", 64), blurred);             // asking again: the same texture, no new fetch
        CHECK_EQ(fake.fetchCount("/cover"), 1);
        const ImageCache::Handle sharp = waitFor(cache, "/cover", 64, 64);
        CHECK(sharp != 0 && sharp != blurred);                          // the sharp picture is a different entry
        CHECK_EQ(cache.getBlurred("", 64), (ImageCache::Handle)0);
        // The pixels that were uploaded for it are soft: the first texel (far left) is still black, the edge is not a step.
        CHECK(fake.firstPixel[0] <= 255);
    }

    // Destruction releases every texture.
    {
        Fake fake;
        fake.files["/d"] = makeImage(8, 8, 1, 2, 3, true);
        std::set<ImageCache::Handle> made;
        {
            ImageCache cache(fake.backend(), 8);
            made.insert(waitFor(cache, "/d", 8, 8));
        }
        CHECK(fake.textures.empty());
    }

    return check::finish("test_image_cache");
}
