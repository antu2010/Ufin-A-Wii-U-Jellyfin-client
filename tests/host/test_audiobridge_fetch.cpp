// The AudioBridge download (audiobridge_fetch.h) against a fake GitHub and real ZIP files (made with `zip`):
// the right asset, a verified module, and a replace that never loses the module already there.
#include "check.h"
#include "audiobridge_fetch.h"
#include "plugin_toggle.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb/stb_image.h>

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unistd.h>

static std::string get(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
static void sh(const std::string& cmd) { CHECK_EQ(std::system(cmd.c_str()), 0); }

int main() {
    char tmpl[] = "/tmp/ufin_bridge_XXXXXX";
    const std::string root = mkdtemp(tmpl), mods = root + "/modules", work = root + "/work";
    std::string module = "\x7f" "ELF";
    for (int i = 0; i < 20000; i++) module += (char)('a' + i % 23);
    const std::string inside = root + "/in/wiiu/environments/aroma/modules";
    sh("mkdir -p '" + inside + "'");
    std::ofstream(inside + "/homebrew_audiobridge.wms", std::ios::binary) << module;
    std::ofstream(root + "/in/README.txt") << "hello";
    sh("cd '" + root + "/in' && zip -qr ../deflated.zip . && zip -qr0 ../stored.zip .");
    const std::string zip = get(root + "/deflated.zip");

    std::string out, error, tag;
    CHECK(bridge::unzipModule(zip, out, error));
    CHECK(out == module);
    CHECK(bridge::unzipModule(get(root + "/stored.zip"), out, error));
    CHECK(out == module);
    CHECK(!bridge::unzipModule(zip.substr(0, zip.size() - 8), out, error));
    CHECK(!bridge::unzipModule("not a zip at all, but long enough to look at", out, error));

    CHECK_STR(bridge::sha256Hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    std::string digest = bridge::sha256Hex(zip), served = zip;
    bridge::Fetch fetch = [&](const std::string& host, const std::string& path, const std::string&, std::string& body,
                              std::string& e) {
        if (host == "api.github.com") {
            body = R"({"tag_name":"v1.2.0","assets":[{"name":"WiiU-AudioBridge-v1.2.0.zip","digest":"sha256:)" + digest +
                   R"(","browser_download_url":"https://github.com/a/b/releases/download/v1.2.0/x.zip"}]})";
            return true;
        }
        if (host == "github.com" && path == "/a/b/releases/download/v1.2.0/x.zip") { body = served; return true; }
        e = "404";
        return false;
    };
    CHECK(bridge::download(fetch, out, tag, error));
    CHECK(out == module);
    CHECK_STR(tag, "v1.2.0");
    served[100] ^= 1;
    CHECK(!bridge::download(fetch, out, tag, error)); // checksum
    bridge::Asset a;
    CHECK(!bridge::parseRelease(R"({"assets":[{"name":"x.zip","browser_download_url":"https://evil.example/x.zip"}]})", a));

    CHECK_STR(bridge::installedTag(work), "");
    CHECK(bridge::install(module, "v1.2.0", mods, work, error)); // no module yet
    CHECK(get(mods + "/homebrew_audiobridge.wms") == module);
    CHECK_STR(bridge::installedTag(work), "v1.2.0");
    CHECK(bridge::install(module + "2", "v1.3.0", mods, work, error)); // replaced, the old one kept
    CHECK(get(mods + "/homebrew_audiobridge.wms") == module + "2");
    CHECK(get(work + "/audiobridge.wms.bak") == module);
    CHECK(!plugintoggle::isFile(work + "/audiobridge.new"));
    sh("mkdir -p '" + work + "/audiobridge.new'"); // the temporary file cannot be written
    CHECK(!bridge::install(module, "v1.4.0", mods, work, error));
    CHECK(get(mods + "/homebrew_audiobridge.wms") == module + "2");
    CHECK_STR(bridge::installedTag(work), "v1.3.0");

    sh("rm -rf '" + root + "'");
    return check::finish("test_audiobridge_fetch");
}
