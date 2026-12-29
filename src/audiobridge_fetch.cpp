#include "audiobridge_fetch.h"

#include <sys/stat.h>

#include <cstdint>
#include <cstdio>

#include <mbedtls/sha256.h>
#include <stb/stb_image.h> // zlib decoder (the implementation is in image_cache.cpp)

#include "plugin_toggle.h"
#include "vendor/cJSON.h"

namespace bridge {
namespace {

constexpr size_t kMaxModule = 2 * 1024 * 1024;

std::string text(const cJSON* o, const char* key) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

bool endsWith(const std::string& s, const std::string& end) {
    return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

uint32_t le(const std::string& s, size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = bytes - 1; i >= 0; i--) v = (v << 8) | (uint8_t)s[at + (size_t)i];
    return v;
}

uint32_t crc32(const std::string& d) {
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : d) {
        c ^= b;
        for (int i = 0; i < 8; i++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

bool writeFile(const std::string& path, const std::string& data) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = (std::fclose(f) == 0) && ok;
    return ok;
}

std::string readFile(const std::string& path) {
    std::string out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0 && out.size() <= kMaxModule) out.append(buf, n);
    std::fclose(f);
    return out;
}

} // namespace

bool parseRelease(const std::string& json, Asset& out) {
    cJSON* root = cJSON_Parse(json.c_str());
    if (!root) return false;
    Asset best;
    bool found = false;
    const cJSON* a = nullptr;
    cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(root, "assets")) {
        const std::string name = text(a, "name"), url = text(a, "browser_download_url");
        const bool raw = name == plugintoggle::kAudioBridge;
        if (!raw && (found || !endsWith(name, ".zip"))) continue;
        const std::string start = "https://github.com/";
        if (url.compare(0, start.size(), start) != 0) continue; // only ever from GitHub
        best.host = "github.com";
        best.path = url.substr(start.size() - 1);
        best.zip = !raw;
        const std::string digest = text(a, "digest"), kind = "sha256:";
        best.sha256 = digest.compare(0, kind.size(), kind) == 0 ? digest.substr(kind.size()) : "";
        found = true;
        if (raw) break;
    }
    best.tag = text(root, "tag_name");
    cJSON_Delete(root);
    if (found) out = best;
    return found;
}

bool unzipModule(const std::string& zip, std::string& module, std::string& error) {
    error = "the downloaded ZIP is damaged";
    if (zip.size() < 22) return false;
    size_t end = zip.size() - 22; // the end record is followed by at most a 64 KB comment
    const size_t stop = zip.size() > 22 + 65535 ? zip.size() - 22 - 65535 : 0;
    while (le(zip, end, 4) != 0x06054b50u) {
        if (end == stop) return false;
        end--;
    }
    size_t at = le(zip, end + 16, 4);
    for (uint32_t i = 0, count = le(zip, end + 10, 2); i < count; i++) {
        if (at + 46 > zip.size() || le(zip, at, 4) != 0x02014b50u) return false;
        const uint32_t method = le(zip, at + 10, 2), crc = le(zip, at + 16, 4), packed = le(zip, at + 20, 4),
                       size = le(zip, at + 24, 4), nameLen = le(zip, at + 28, 2),
                       skip = le(zip, at + 30, 2) + le(zip, at + 32, 2), local = le(zip, at + 42, 4);
        if (at + 46 + nameLen > zip.size()) return false;
        const std::string name = zip.substr(at + 46, nameLen);
        at += 46 + nameLen + skip;
        const size_t slash = name.rfind('/');
        if (name.substr(slash == std::string::npos ? 0 : slash + 1) != plugintoggle::kAudioBridge) continue;
        if (local + 30 > zip.size() || le(zip, local, 4) != 0x04034b50u) return false;
        const size_t data = local + 30 + le(zip, local + 26, 2) + le(zip, local + 28, 2);
        if (data > zip.size() || packed > zip.size() - data || size == 0 || size > kMaxModule) return false;
        std::string out(size, '\0');
        if (method == 0 && packed == size) {
            out = zip.substr(data, size);
        } else if (method != 8 || stbi_zlib_decode_noheader_buffer(&out[0], (int)size, zip.data() + data,
                                                                    (int)packed) != (int)size) {
            return false;
        }
        if (crc32(out) != crc) return false;
        module.swap(out);
        error.clear();
        return true;
    }
    error = std::string("the release has no ") + plugintoggle::kAudioBridge;
    return false;
}

std::string sha256Hex(const std::string& data) {
    unsigned char h[32];
    mbedtls_sha256_ret((const unsigned char*)data.data(), data.size(), h, 0);
    char hex[65];
    for (int i = 0; i < 32; i++) std::snprintf(hex + i * 2, 3, "%02x", h[i]);
    return std::string(hex, 64);
}

bool download(const Fetch& fetch, std::string& module, std::string& tag, std::string& error) {
    std::string json, body;
    if (!fetch(kApiHost, kApiPath, "User-Agent: Ufin\r\nAccept: application/vnd.github+json\r\n", json, error))
        return false;
    Asset a;
    if (!parseRelease(json, a)) { error = "GitHub's answer has no AudioBridge download"; return false; }
    if (!fetch(a.host, a.path, "User-Agent: Ufin\r\n", body, error)) return false;
    if (!a.sha256.empty() && sha256Hex(body) != a.sha256) { error = "the download does not match its checksum"; return false; }
    std::string m;
    if (a.zip) {
        if (!unzipModule(body, m, error)) return false;
    } else {
        m.swap(body);
    }
    if (m.size() > kMaxModule || m.compare(0, 4, "\x7f" "ELF") != 0) { error = "the download is not a Wii U module"; return false; }
    module.swap(m);
    tag = a.tag;
    return true;
}

bool install(const std::string& module, const std::string& tag, const std::string& modulesDir,
             const std::string& workDir, std::string& error) {
    mkdir(modulesDir.c_str(), 0777);
    mkdir(workDir.c_str(), 0777);
    // Temporary and backup copies live outside the modules folder, so the loader never sees them.
    const std::string target = modulesDir + "/" + plugintoggle::kAudioBridge;
    const std::string fresh = workDir + "/audiobridge.new", backup = workDir + "/audiobridge.wms.bak";
    if (!writeFile(fresh, module) || readFile(fresh) != module) {
        std::remove(fresh.c_str());
        error = "could not write to the SD card";
        return false;
    }
    const bool had = plugintoggle::isFile(target);
    if (had) {
        std::remove(backup.c_str());
        if (std::rename(target.c_str(), backup.c_str()) != 0) {
            std::remove(fresh.c_str());
            error = "could not move the old module aside";
            return false;
        }
    }
    if (std::rename(fresh.c_str(), target.c_str()) != 0) {
        if (had) std::rename(backup.c_str(), target.c_str());
        std::remove(fresh.c_str());
        error = "could not put the module in place";
        return false;
    }
    writeFile(workDir + "/audiobridge.version", tag);
    return true;
}

std::string installedTag(const std::string& workDir) {
    std::string t = readFile(workDir + "/audiobridge.version");
    return t.size() <= 32 ? t : "";
}

} // namespace bridge
