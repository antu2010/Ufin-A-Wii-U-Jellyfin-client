// Christmas snow: on Christmas Eve and Christmas Day the snow turns itself on, for that session only -- it is never written
// to config.json, so the saved Snow setting is exactly what the person chose. Pure functions (host-tested).
#pragma once

namespace christmas {

// month: 1..12, day: 1..31 (the console's local date).
inline bool isChristmasDay(int month, int day) { return month == 12 && (day == 24 || day == 25); }

// Is the snow falling? `saved` is the Snow setting. On Christmas it is on by itself, unless the person has touched the
// Snow setting during this session (`touched`): from then on their choice, and only theirs, decides.
inline bool snowOn(bool saved, bool christmas, bool touched) { return saved || (christmas && !touched); }

// What a press of the Snow setting should store: the opposite of what is showing now (so on Christmas, with the snow on by
// itself, the first press turns it off for the session; the saved value stays false).
inline bool toggledSaved(bool saved, bool christmas, bool touched) { return !snowOn(saved, christmas, touched); }

} // namespace christmas
