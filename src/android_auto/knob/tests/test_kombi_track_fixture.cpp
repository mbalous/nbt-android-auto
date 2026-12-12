#include "kombi_track_fixture.hpp"
#include <assert.h>

int main() {
    using namespace kombi_track_fixture;
    const uint16_t title[] = {0x0041, 0x00e9};
    const uint8_t expected[] = {
        0, 0, 0,
        0, 1, 0x17, 3, 0, 2, 0, 0, 0, 1,
        0, 2, 0x17, 2, 1, 1, 0, 0, 0x41, 0, 0xe9, 0, 0, 0,
        0, 3, 0x17, 3, 0, 1, 0, 0, 0, 2,
        0xff, 0xff, 0x17, 0xff, 0xff, 0xff, 0, 0, 0, 0xff
    };
    assert(content(0x17, Title(title, title + 2)) == Bytes(expected, expected + sizeof(expected)));
    assert(content(0x17, Title(40, 'a')) == content(0x17, Title(25, 'a')));
    Title cutoff(24, 'a');
    cutoff.push_back(0xd83d);
    cutoff.push_back(0xde00);
    assert(content(0x17, cutoff) == content(0x17, Title(24, 'a')));
    const uint8_t next[] = {0x17, 0, 3, 0, 0, 0, 3};
    const uint8_t previous[] = {0x17, 0, 3, 0, 0, 0, 1};
    const uint8_t metadata[] = {0x17, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 3};
    assert(position(0x17, true) == Bytes(next, next + sizeof(next)));
    assert(position(0x17, false) == Bytes(previous, previous + sizeof(previous)));
    assert(info(0x17) == Bytes(metadata, metadata + sizeof(metadata)));
}
