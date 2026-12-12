#ifndef NBT_CLUSTER_MODEL_HPP
#define NBT_CLUSTER_MODEL_HPP

#include <stddef.h>
#include <stdint.h>

namespace cluster_model {
enum Model { inconclusive, sixWa, sixWb };

inline unsigned packedId(const uint8_t* data, size_t i) {
    const size_t p = i + i / 2;
    return i % 2 ? ((data[p] & 15u) << 8) | data[p + 1] : (data[p] << 4) | (data[p + 1] >> 4);
}

inline Model functions(const uint8_t* data, size_t length) {
    const size_t ids = (length / 3) * 2 + (length % 3 == 2);
    if (ids < 3 || ids % 2 == 0 || length % 3 != 2) return inconclusive;
    unsigned previous = packedId(data, 0);
    Model model = inconclusive;
    for (size_t i = 1; i < ids; i += 2) {
        const unsigned start = packedId(data, i), end = packedId(data, i + 1);
        if (start <= previous || start > end) return inconclusive;
        if (end == 0xc0a) {
            if (start == 0xc03) model = sixWa;
            if (start == 0xc01) model = sixWb;
        }
        previous = end;
    }
    return model;
}

inline Model select(Model forced, Model functionsModel, int imageReply) {
    if (forced != inconclusive) return forced;
    return functionsModel == sixWa && imageReply == 0 ? sixWa : sixWb;
}

inline unsigned nextBuffer(unsigned active) { return active == 0x05 ? 0x06 : 0x05; }
}
#endif
