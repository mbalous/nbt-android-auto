#include "../interruption.hpp"
#include <assert.h>

using nbt::Interruption;

int main() {
    const uint64_t session = 0x100000001ULL;
    Interruption i;
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(1100, session, 0xf6, 3, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 1200);
    i.source(0xf6, 0, true, false, 2500);
    assert(i.poll(3300, session, 0xf6, 3, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 3400);
    assert(i.poll(5399, session, 0xf6, 3, false) == Interruption::None);
    assert(i.poll(5400, session, 0xf6, 3, false) == Interruption::Resume);
    assert(i.poll(5500, session, 0xf6, 3, false) == Interruption::None);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 3, false) == Interruption::None);
    assert(i.poll(1050, session, 0xf6, 2, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 1100);
    assert(i.poll(3100, session, 0xf6, 3, false) == Interruption::None);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(false);
    assert(i.poll(1100, session, 0xf6, 2, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 1200);
    assert(i.poll(3200, session, 0xf6, 3, false) == Interruption::None);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(2500, session, 0xf6, 2, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 2600);
    assert(i.poll(4600, session, 0xf6, 3, false) == Interruption::None);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(2500, session, 0xf6, 3, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 2600);
    assert(i.poll(4600, session, 0xf6, 3, false) == Interruption::None);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(1100, session, 0xf6, 3, false) == Interruption::None);
    i.userAction();
    i.source(0xf6, 0, false, false, 1200);
    assert(i.poll(3200, session, 0xf6, 3, false) == Interruption::None);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(1100, session, 0xf6, 3, false) == Interruption::None);
    i.source(1, -1, false, false, 1200);
    assert(i.poll(3200, session, 0xf6, 3, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 3300);
    assert(i.poll(3400, session, 0xf6, 3, false) == Interruption::None);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(1100, session, 0xf6, 3, false) == Interruption::None);
    i.source(1, -1, false, false, 1200);
    i.source(0xf6, 0, false, false, 1300);
    assert(i.poll(3300, session, 0xf6, 3, false) == Interruption::None);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(1100, session, 0xf6, 3, false) == Interruption::None);
    i.shortVoice(1200, 0);
    i.source(0xf6, 4, false, false, 1300);
    assert(i.poll(3300, session, 0xf6, 3, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 3400);
    assert(i.poll(3400, session, 0xf6, 3, true) == Interruption::None);
    assert(i.poll(3500, session, 0xf6, 3, false) == Interruption::Resume);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(1100, session, 0xf6, 3, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 1200);
    assert(i.poll(3200, session + 1, 0xf6, 3, false) == Interruption::None);
    i.reset();
    assert(i.poll(4000, session, 0xf6, 3, false) == Interruption::None);

    i.source(0xf6, 0, false, false, 5000);
    i.shortVoice(5000, 0);
    assert(i.poll(5000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(5100, session, 0xf6, 3, false) == Interruption::None);
    assert(i.poll(8999, session, 0xf6, 3, false) == Interruption::None);
    assert(i.poll(9000, session, 0xf6, 3, false) == Interruption::Resume);

    i.reset();
    i.source(0xf6, 0, true, false, 1000);
    assert(i.poll(1000, session, 0xf6, 2, false) == Interruption::Pause);
    i.pauseSent(true);
    assert(i.poll(1100, session, 0xf6, 3, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 1200);
    i.source(0xf6, 0, false, true, 2500);
    assert(i.poll(5000, session, 0xf6, 3, false) == Interruption::None);
    i.source(0xf6, 0, false, false, 5100);
    assert(i.poll(7100, session, 0xf6, 0, false) == Interruption::None);
}
