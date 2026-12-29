#include "check.h"
#include "christmas_logic.h"

int main() {
    using namespace christmas;
    // Only the 24th and 25th of December.
    CHECK(isChristmasDay(12, 24) && isChristmasDay(12, 25));
    CHECK(!isChristmasDay(12, 23) && !isChristmasDay(12, 26) && !isChristmasDay(12, 31) && !isChristmasDay(12, 1));
    CHECK(!isChristmasDay(11, 24) && !isChristmasDay(11, 25) && !isChristmasDay(1, 24) && !isChristmasDay(1, 25));
    for (int m = 1; m <= 12; m++) for (int d = 1; d <= 31; d++) if (m != 12 || (d != 24 && d != 25)) CHECK(!isChristmasDay(m, d));

    // Snow: the saved setting wins; Christmas turns it on by itself unless the person has touched the setting.
    CHECK(!snowOn(false, false, false));
    CHECK(snowOn(true, false, false) && snowOn(true, true, false) && snowOn(true, true, true));
    CHECK(snowOn(false, true, false));            // Christmas, nothing saved: on
    CHECK(!snowOn(false, true, true));            // ... but not once they have chosen this session
    // The setting's toggle: on Christmas the first press turns the automatic snow off and saves nothing true.
    CHECK(toggledSaved(false, false, false) == true);   // an ordinary day: off -> on
    CHECK(toggledSaved(true, false, false) == false);   // on -> off
    CHECK(toggledSaved(false, true, false) == false);   // Christmas, auto snow showing: stays "off" in the config, snow stops
    CHECK(!snowOn(toggledSaved(false, true, false), true, true));
    CHECK(toggledSaved(false, true, true) == true);     // a second press brings it back, and saves it
    CHECK(snowOn(toggledSaved(false, true, true), true, true));
    CHECK(toggledSaved(true, true, false) == false);    // saved on, Christmas: a press turns it off
    return check::finish("test_christmas");
}
