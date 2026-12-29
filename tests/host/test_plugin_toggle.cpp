// Switching the background-music plugin on and off (plugin_toggle.h), on a real temporary folder: the other
// audio plugins are never left on beside it, a failed rename changes nothing, and extra copies are kept aside.
#include "check.h"
#include "plugin_toggle.h"

#include <cstdlib>
#include <fstream>
#include <sys/types.h>
#include <unistd.h>
#include <utime.h>

using namespace plugintoggle;

static std::string root, P, M;

static void put(const std::string& path, const std::string& body, time_t when = 1000000) {
    std::ofstream(path) << body;
    struct utimbuf t = {when, when};
    utime(path.c_str(), &t);
}
static std::string get(const std::string& path) {
    std::ifstream f(path);
    std::string s;
    f >> s;
    return s;
}
static void fresh() {
    const std::string cmd = "rm -rf '" + root + "' && mkdir -p '" + P + "' '" + M + "'";
    CHECK_EQ(std::system(cmd.c_str()), 0);
}
static bool has(const char* f) { return isFile(P + "/" + f); }

int main() {
    char tmpl[] = "/tmp/ufin_plugin_XXXXXX";
    root = std::string(mkdtemp(tmpl));
    P = root + "/plugins";
    M = root + "/modules";

    fresh(); // nothing installed
    CHECK(!status(P).installed);
    CHECK(enable(P, M).result == Result::NotInstalled);

    fresh(); // no AudioBridge module: refuse, and leave the others alone
    put(P + "/ufin_background_music.wps.disabled", "bgm");
    put(P + "/diiscordu_voice.wps", "voice");
    CHECK(enable(P, M).result == Result::NoModule);
    CHECK(has("diiscordu_voice.wps") && !has("ufin_background_music.wps"));

    put(M + "/homebrew_audiobridge.wms", "ab"); // on: both others go off
    put(P + "/sd_background_music.wps", "sd");
    Change c = enable(P, M);
    CHECK(c.result == Result::Ok);
    CHECK_EQ(c.turnedOff.size(), 2u);
    CHECK(has("ufin_background_music.wps") && !has("ufin_background_music.wps.disabled"));
    CHECK(!has("diiscordu_voice.wps") && has("diiscordu_voice.wps.disabled"));
    CHECK(!has("sd_background_music.wps") && has("sd_background_music.wps.disabled"));
    CHECK(status(P).enabled);
    CHECK(checkAtStartup(P) == Startup::Nothing);

    CHECK(disable(P).result == Result::Ok); // off again; the others stay off
    CHECK(!has("ufin_background_music.wps") && has("ufin_background_music.wps.disabled"));
    CHECK(!has("diiscordu_voice.wps") && !has("sd_background_music.wps"));

    fresh(); // a leftover .disabled beside an enabled plugin: the newer copy stays, the older is kept as .old
    put(M + "/homebrew_audiobridge.wms", "ab");
    put(P + "/ufin_background_music.wps.disabled", "bgm");
    put(P + "/diiscordu_voice.wps", "newvoice", 3000000);
    put(P + "/diiscordu_voice.wps.disabled", "oldvoice", 2000000);
    CHECK(enable(P, M).result == Result::Ok);
    CHECK_STR(get(P + "/diiscordu_voice.wps.disabled"), "newvoice");
    CHECK_STR(get(P + "/diiscordu_voice.wps.old"), "oldvoice");
    CHECK(!has("diiscordu_voice.wps"));

    put(P + "/ufin_background_music.wps.disabled", "update", 4000000); // package update while switched on
    CHECK(checkAtStartup(P) == Startup::Updated);
    CHECK_STR(get(P + "/ufin_background_music.wps"), "update");
    CHECK(!has("ufin_background_music.wps.disabled"));

    put(P + "/sd_background_music.wps", "sd"); // another one switched on since: Ufin's goes off
    CHECK(checkAtStartup(P) == Startup::SwitchedOff);
    CHECK(!has("ufin_background_music.wps") && has("sd_background_music.wps"));

    fresh(); // a rename that fails (a folder is in the way) changes nothing
    put(M + "/homebrew_audiobridge.wms", "ab");
    put(P + "/ufin_background_music.wps.disabled", "bgm");
    put(P + "/diiscordu_voice.wps", "voice");
    put(P + "/sd_background_music.wps", "sd");
    CHECK_EQ(std::system(("mkdir -p '" + P + "/sd_background_music.wps.disabled/x'").c_str()), 0);
    c = enable(P, M);
    CHECK(c.result == Result::Failed);
    CHECK_STR(c.failedFile, "sd_background_music.wps");
    CHECK(has("diiscordu_voice.wps") && has("sd_background_music.wps"));
    CHECK(!has("ufin_background_music.wps") && has("ufin_background_music.wps.disabled"));

    CHECK_EQ(std::system(("rm -rf '" + root + "'").c_str()), 0);
    return check::finish("test_plugin_toggle");
}
