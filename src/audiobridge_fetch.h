// audiobridge_fetch.h -- gets the latest AudioBridge module (homebrew_audiobridge.wms) from its GitHub releases
// and puts it on the SD card. The background-music plugin plays through it; Ufin's own release does not ship it.
//
// The network is one injected function, so all of this is host-tested (tests/host/test_audiobridge_fetch.cpp).
#pragma once

#include <functional>
#include <string>

namespace bridge {

constexpr const char* kWorkDir = "/vol/external01/wiiu/apps/ufin"; // temporary file, backup and version note
constexpr const char* kApiHost = "api.github.com";
constexpr const char* kApiPath = "/repos/antu2010/WiiU-AudioBridge/releases/latest";

// GET https://host + path. True only for a complete "200" answer.
using Fetch = std::function<bool(const std::string& host, const std::string& path, const std::string& headers,
                                 std::string& body, std::string& error)>;

struct Asset {
    std::string tag;    // "v1.0.0"
    std::string host, path;
    std::string sha256; // hex, empty if GitHub gave none
    bool zip = false;   // else the .wms itself
};
// The releases/latest answer: the asset called homebrew_audiobridge.wms if there is one, else the ZIP.
bool parseRelease(const std::string& json, Asset& out);

// The module out of a release ZIP (stored or deflated), checked against the ZIP's CRC.
bool unzipModule(const std::string& zip, std::string& module, std::string& error);

std::string sha256Hex(const std::string& data);

// Asks for the latest release and downloads its module. Nothing is written.
bool download(const Fetch& fetch, std::string& module, std::string& tag, std::string& error);

// Replaces the module in modulesDir. The old one is kept in workDir; on any failure it stays in place.
bool install(const std::string& module, const std::string& tag, const std::string& modulesDir,
             const std::string& workDir, std::string& error);

// The release Ufin last installed, "" if it never did.
std::string installedTag(const std::string& workDir);

} // namespace bridge
