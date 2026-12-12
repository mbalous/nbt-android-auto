#ifndef NBT_VOLUME_EVENT_HPP
#define NBT_VOLUME_EVENT_HPP

#include <stddef.h>
#include <stdint.h>

namespace volume_event {

const char* const kFile = "/fs/ram3/nbt-aa-native/volume-event";
const char* const kOptIn = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/aa-volume-overlay";

enum Input { kNone, kDown, kUp };

inline Input control(unsigned instance, unsigned function, const uint8_t* data, size_t size) {
    if (instance == 0x0c && function == 0xc01 && size == 2) {
        if (!data[1]) return kNone;
        return data[0] == 1 ? kDown : data[0] == 2 ? kUp : kNone;
    }
    if (instance == 0x02 && function == 0x401 && size == 4 && !data[0] && !data[1]) {
        if (!data[3]) return kNone;
        return data[2] == 1 ? kDown : data[2] == 2 ? kUp : kNone;
    }
    return kNone;
}

struct Level {
    unsigned value, maximum;
};

inline bool entertainment(const uint8_t* data, size_t size, Level& level) {
    if (size != 5 || data[0] != 1 || data[1] || data[3] || !data[4] || data[2] > data[4])
        return false;
    level.value = data[2];
    level.maximum = data[4];
    return true;
}

class Correlator {
    long long lastInput_;
    Input direction_;
    bool haveLevel_, published_;
    Level level_;
public:
    Correlator() : lastInput_(-1), direction_(kNone), haveLevel_(false), published_(false), level_() {}

    void input(Input action, long long now) {
        if (action != kUp && action != kDown) return;
        if (direction_ == action && now - lastInput_ < 25) return; // copies to multiple MOST recipients
        lastInput_ = now;
        direction_ = action;
        published_ = false;
    }

    bool report(Level next, long long now) {
        const bool comparable = haveLevel_ && level_.maximum == next.maximum;
        const bool higher = !comparable || next.value > level_.value;
        const bool lower = !comparable || next.value < level_.value;
        level_ = next;
        haveLevel_ = true;
        if (lastInput_ < 0 || now < lastInput_ || now - lastInput_ > 350) return false;
        if (comparable && ((higher && direction_ == kDown) || (lower && direction_ == kUp)))
            return false;
        const bool endpoint = (direction_ == kUp && next.value == next.maximum) ||
                              (direction_ == kDown && next.value == 0);
        if (!higher && !lower && (published_ || !endpoint)) return false;
        published_ = true;
        return true;
    }
};

} // namespace volume_event

#endif
