#ifndef NBT_KOMBI_TRACK_FIXTURE_HPP
#define NBT_KOMBI_TRACK_FIXTURE_HPP

#include <stddef.h>
#include <stdint.h>
#include <vector>

namespace kombi_track_fixture {
typedef std::vector<uint8_t> Bytes;
typedef std::vector<uint16_t> Title;

inline void appendWord(Bytes& out, unsigned value) {
    out.push_back((uint8_t)(value >> 8));
    out.push_back((uint8_t)value);
}

inline void appendRow(Bytes& out, unsigned row, uint8_t id, bool information, bool top) {
    appendWord(out, row);
    out.push_back(id);
    out.push_back(information ? 2 : 3);
    out.push_back(information ? 1 : 0);
    out.push_back(top ? 2 : 1);
    out.push_back(0);
}

inline Bytes content(uint8_t id, const Title& title) {
    Bytes out(3, 0);
    appendRow(out, 1, id, false, true);
    appendWord(out, 0);
    out.push_back(1);
    appendRow(out, 2, id, true, false);
    for (size_t i = 0; i < title.size() && i < 25 && title[i]; ++i) {
        if (i == 24 && title[i] >= 0xd800 && title[i] <= 0xdbff) break;
        appendWord(out, title[i]);
    }
    appendWord(out, 0);
    out.push_back(0);
    appendRow(out, 3, id, false, false);
    appendWord(out, 0);
    out.push_back(2);
    const uint8_t end[] = {0xff, 0xff, id, 0xff, 0xff, 0xff, 0, 0, 0, 0xff};
    out.insert(out.end(), end, end + sizeof(end));
    return out;
}

inline Bytes position(uint8_t id, bool next) {
    const uint8_t data[] = {id, 0, 3, 0, 0, 0, (uint8_t)(next ? 3 : 1)};
    return Bytes(data, data + sizeof(data));
}

inline Bytes info(uint8_t id) {
    Bytes out(14, 0);
    out[0] = id;
    out[1] = 3;
    out[11] = 4;
    out[12] = 4;
    out[13] = 3;
    return out;
}
}
#endif
