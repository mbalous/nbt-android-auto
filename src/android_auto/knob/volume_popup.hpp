#ifndef NBT_VOLUME_POPUP_HPP
#define NBT_VOLUME_POPUP_HPP

#include "volume_event.hpp"
#include <limits.h>

namespace volume_popup {

struct Event {
    long long timestamp;
    volume_event::Level level;
};

namespace detail {
inline bool decimal(const char*& p, const char* end, long long limit, long long& value) {
    if (p == end || *p < '0' || *p > '9') return false;
    value = 0;
    do {
        const int digit = *p++ - '0';
        if (value > (limit - digit) / 10) return false;
        value = value * 10 + digit;
    } while (p != end && *p >= '0' && *p <= '9');
    return true;
}
}

inline bool parse(const char* record, size_t size, Event& event) {
    // The atomic producer writes exactly one line; never accept a partial read.
    if (size > 28) return false; // 19 timestamp digits, two spaces, two bytes in decimal, newline
    const char* p = record;
    const char* const end = record + size;
    long long timestamp, level, maximum;
    if (!detail::decimal(p, end, LLONG_MAX, timestamp) || p == end || *p++ != ' ' ||
        !detail::decimal(p, end, 255, level) || p == end || *p++ != ' ' ||
        !detail::decimal(p, end, 255, maximum) || end - p != 1 || *p != '\n' ||
        maximum == 0 || level > maximum)
        return false;
    event.timestamp = timestamp;
    event.level.value = static_cast<unsigned>(level);
    event.level.maximum = static_cast<unsigned>(maximum);
    return true;
}

class State {
    enum { kDurationMs = 2000 };
    bool active_;
    long long since_;
    long long latest_;
    volume_event::Level level_;

public:
    State() : active_(false), since_(0), latest_(-1), level_() {}

    // Pass false whenever projection is disabled, hidden, preempted or ending.
    void update(long long now, bool projectionVisible, const Event* event) {
        if (!projectionVisible) {
            active_ = false;
            latest_ = -1;
            return;
        }
        if (!active_) {
            active_ = true;
            since_ = now;
        }
        if (!event || event->timestamp <= since_ || event->timestamp <= latest_ ||
            event->timestamp > now || now - event->timestamp >= kDurationMs)
            return;
        latest_ = event->timestamp;
        level_ = event->level;
    }

    bool current(long long now, unsigned& percent) const {
        if (!active_ || latest_ < 0 || now < latest_ || now - latest_ >= kDurationMs) return false;
        percent = (100 * level_.value + level_.maximum / 2) / level_.maximum;
        return true;
    }
};

} // namespace volume_popup

#endif
