#ifndef NBT_PARKING_VIDEO_HPP
#define NBT_PARKING_VIDEO_HPP

#include <stdio.h>
#include <string.h>

namespace parking_video {

inline int property(const char* text, const char* name) {
    char key[16];
    char digits[3];
    int end = 0;
    if (sscanf(text, " { \"%15[^\"]\" : %2[0-9] } %n", key, digits, &end) != 2 ||
        !end || text[end] || strcmp(key, name))
        return -1;
    return digits[1] ? (digits[0] - '0') * 10 + digits[1] - '0' : digits[0] - '0';
}

enum { kProjectionSource = 0x16 };

inline bool foreignSource(int source) {
    return source > 0 && source != kProjectionSource;
}

inline bool mayRemoveConnection(bool attempted, bool parked, int source) {
    return attempted && !parked && (source == 0 || source == kProjectionSource);
}

struct Parking {
    int gear, pdc;
    Parking() : gear(-1), pdc(-1) {}

    void update(int nextGear, int nextPdc) {
        if (nextGear >= 0) gear = nextGear;
        if (nextPdc == 1 || nextPdc == 2) pdc = nextPdc;
    }

    bool active() const { return gear == 2 || pdc == 1; }
};

struct Visibility {
    long long hideAt;
    Visibility() : hideAt(0) {}

    bool show(long long now, bool page, bool shown, bool blocked) {
        if (blocked) {
            hideAt = 0;
            return false;
        }
        if (page) {
            hideAt = 0;
            return true;
        }
        if (!hideAt) hideAt = now + 400;
        return shown && now < hideAt;
    }
};

}
#endif
