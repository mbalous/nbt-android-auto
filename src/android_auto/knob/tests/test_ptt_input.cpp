#include "most/client.hpp"
#include "car/ccs_config.hpp"
#include "car/ccs_decoder.hpp"
#include "car/ptt.hpp"
#define private public
#include "car/ccs_input.hpp"
#undef private
#include "../ref/car/ccs_input.cpp"
#include <assert.h>
#include <vector>

namespace nbt { namespace most {
const char* linkStateName(LinkState) { return "test"; }
} }

static void record(const nbt::car::CcsEvent& event, void* context) {
    static_cast<std::vector<nbt::car::CcsEvent>*>(context)->push_back(event);
}

static bool filter(const nbt::most::View& message, void*) {
    return message.len == 7 && message.data[2] == 42;
}

int main() {
    nbt::car::CcsInput input;
    std::vector<nbt::car::CcsEvent> events;
    input.cb_ = record;
    input.user_ = &events;
    uint8_t value = 1;
    nbt::most::View message = {};
    message.data = &value;
    message.len = 1;
    message.rxMs = 100;
    input.onPtt(message);
    value = 0; message.rxMs = 849;
    input.onPtt(message);
    assert(events.empty());
    value = 1; message.rxMs = 1000;
    input.onPtt(message);
    message.rxMs = 1010;
    input.onPtt(message);  // duplicate receiver copy must not restart the hold timer
    value = 0; message.rxMs = 1750;
    input.onPtt(message);
    input.onPtt(message);
    assert(events.size() == 2 && events[0].keycode == nbt::AAK_SEARCH && events[0].down &&
           events[1].keycode == nbt::AAK_SEARCH && !events[1].down);
    value = 1; message.rxMs = 2000;
    input.onPtt(message);
    input.onLink(nbt::most::kDetached);
    value = 0; message.rxMs = 3000;
    input.onPtt(message);
    assert(events.size() == 2);
    value = 1; message.rxMs = 4000;
    input.onPtt(message);
    message.rxMs = 6000; // previous release was lost
    input.onPtt(message);
    value = 0; message.rxMs = 6010;
    input.onPtt(message);
    assert(events.size() == 2);

    input.setControllerFilter(filter, NULL);
    uint8_t ccs[] = {1, 0x1d, 42, 1, 0, 0, 2};
    message.fblock = 0xe5; message.inst = 1; message.fkt = 0xc20; message.op = 0xc;
    message.data = ccs; message.len = sizeof(ccs);
    input.onController(message);
    assert(events.size() == 2);
    ccs[2] = 43;
    input.onController(message);
    assert(events.size() == 3 && events.back().down && !strcmp(events.back().what, "BACK"));
}
