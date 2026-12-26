#pragma once
#include <Arduino.h>

// Text helpers shared by the PWR, BAT and STAT parsers.

inline String trimWS(const String& s) {
    String r = s;
    r.trim();
    return r;
}

// True when the token is a plain integer (optional leading '-'). An empty,
// sign-only or non-numeric value is "absent", never a number: the '-'
// placeholder must not become 0 and fail the voltage gate.
inline bool isIntegerToken(const String& s) {
    size_t start = (s.length() > 0 && s[0] == '-') ? 1 : 0;
    if (start >= s.length()) return false;   // empty or lone sign, no digits
    for (size_t i = start; i < s.length(); i++) {
        if (!isDigit(s[i])) return false;
    }
    return true;
}

// True for a state that only lost bytes can produce: a number ("15500", "88%"),
// a piece of a known word ("Nor") or a word joined to the next "-" column.
// Unknown words are accepted, because they can be an alarm.
inline bool isBrokenState(const String& s) {
    if (s.length() == 0 || s == "-") return false;
    if (isDigit(s[0]) || s[0] == '-' || s[s.length() - 1] == '-') return true;
    for (const char *word : {"Normal", "Charge", "Dischg", "Idle", "Absent"}) {
        if (s != word && strstr(word, s.c_str())) return true;
    }
    return false;
}

// True if a line that starts with this word is the rest of a data row that lost
// its beginning, not a text line such as "Command completed" or a page prompt
inline bool isRowRemainder(const String& s) {
    return s == "-" || s == "Normal" || s == "Charge" || s == "Dischg" ||
           s == "Idle" || s == "Absent" || isBrokenState(s);
}
