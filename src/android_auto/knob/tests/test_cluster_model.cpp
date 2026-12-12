#include "../cluster_model.hpp"
#include <assert.h>

int main() {
    using namespace cluster_model;
    const uint8_t extended[] = {0x00, 0x3c, 0x03, 0xc0, 0xa0};
    const uint8_t full[] = {0x00, 0x3c, 0x01, 0xc0, 0xa0};
    const uint8_t backwards[] = {0x00, 0x3c, 0x10, 0xc0, 0xa0};
    assert(functions(extended, sizeof(extended)) == sixWa);
    assert(functions(full, sizeof(full)) == sixWb);
    assert(functions(backwards, sizeof(backwards)) == inconclusive);
    assert(functions(extended, sizeof(extended) - 1) == inconclusive);
    assert(select(inconclusive, sixWa, 0) == sixWa);
    assert(select(inconclusive, sixWa, 1) == sixWb);
    assert(select(inconclusive, sixWa, -1) == sixWb);
    assert(select(inconclusive, sixWb, 0) == sixWb);
    assert(select(inconclusive, inconclusive, 0) == sixWb);
    assert(select(sixWa, sixWb, 1) == sixWa);
    assert(select(sixWb, sixWa, 0) == sixWb);
    assert(nextBuffer(0x05) == 0x06 && nextBuffer(0x06) == 0x05);
}
