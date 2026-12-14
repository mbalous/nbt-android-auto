#include "../volume_event.hpp"
#include "../volume_popup.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace volume_event;

static void require(bool value, const char* message) {
    if (!value) {
        fprintf(stderr, "%s\n", message);
        exit(1);
    }
}

static bool record(const char* text, volume_popup::Event& event) {
    return volume_popup::parse(text, strlen(text), event);
}

static void popup() {
    volume_popup::Event event;
    require(record("9223372036854775807 255 255\n", event), "largest valid record");
    require(!record("9223372036854775808 1 1\n", event), "timestamp overflow");
    require(!record("1040 256 256\n", event), "non-byte level");
    require(!record("1040 1 0\n", event) && !record("1040 15 14\n", event), "invalid range");
    require(!record("1040 1 2", event) && !record("1040 1 2\n0", event), "incomplete or extra data");
    require(!record("+1040 1 2\n", event) && !record("1040 -1 2\n", event), "unexpected signs");

    volume_popup::State state;
    unsigned percent = 0;
    require(record("1000 3 8\n", event), "parse car report into popup event");
    state.update(1000, true, &event);
    require(!state.current(1000, percent), "do not replay a startup record");
    require(record("1040 3 8\n", event), "parse first fresh report");
    state.update(1020, true, &event);
    require(!state.current(1020, percent), "future event is not displayed");
    state.update(1050, true, &event);
    require(state.current(1050, percent) && percent == 38, "actual normalized level, rounded");
    state.update(2900, true, &event);
    require(state.current(3039, percent) && !state.current(3040, percent),
            "duplicate reads do not extend the timeout");

    require(record("3050 0 42\n", event), "parse minimum report");
    state.update(3050, true, &event);
    require(state.current(3050, percent) && percent == 0, "display actual minimum");
    require(record("3090 42 42\n", event), "parse maximum report");
    state.update(3100, true, &event);
    require(record("3070 8 42\n", event), "parse out-of-order report");
    state.update(3110, true, &event);
    require(!record("3120 999 42\n", event), "reject malformed update");
    state.update(3120, true, NULL);
    require(state.current(5089, percent) && percent == 100, "latest adjustment extends popup at the maximum");
    require(!state.current(5090, percent), "expiry follows the latest publisher timestamp");

    require(record("5110 20 42\n", event), "parse preemption-boundary report");
    state.update(5110, false, &event);
    require(!state.current(5110, percent), "hide immediately on preemption");
    state.update(5130, true, &event);
    require(!state.current(5130, percent), "do not replay hidden reports on return");
    require(record("5140 20 42\n", event), "parse first report after return");
    state.update(7140, true, &event);
    require(!state.current(7140, percent), "ignore expired report on first observation");
    require(record("7150 20 42\n", event), "parse live report after return");
    state.update(7150, true, &event);
    require(state.current(7150, percent) && percent == 48, "fresh adjustment after return is shown");
    state.update(7160, false, NULL);
    require(!state.current(7160, percent), "clear in-progress popup when projection leaves");
}

int main() {
    const uint8_t knobUp[] = {2, 3}, knobIdle[] = {0, 0}, wheelDown[] = {0, 0, 1, 1};
    const uint8_t minimum[] = {1, 0, 0, 0, 100}, maximum[] = {1, 0, 100, 0, 100};
    const uint8_t phone[] = {1, 0, 30, 0x19, 100}, invalid[] = {1, 0, 60, 0, 50};
    Level min, max, ignored;
    require(control(0x0c, 0xc01, knobUp, sizeof(knobUp)) == kUp, "multi-step dashboard turn");
    require(control(0x0c, 0xc01, knobIdle, sizeof(knobIdle)) == kNone, "dashboard release is not a turn");
    require(control(2, 0x401, wheelDown, sizeof(wheelDown)) == kDown, "steering-wheel volume down");
    require(control(2, 0x401, wheelDown, 3) == kNone, "truncated wheel message");
    require(entertainment(minimum, sizeof(minimum), min) && min.value == 0 && min.maximum == 100,
            "actual minimum");
    require(entertainment(maximum, sizeof(maximum), max) && max.value == max.maximum, "actual maximum");
    require(!entertainment(phone, sizeof(phone), ignored), "ignore telephone volume");
    require(!entertainment(invalid, sizeof(invalid), ignored), "reject out-of-range level");

    const Level mid = {40, 100}, higher = {42, 100};
    Correlator c;
    require(!c.report(mid, 100), "do not show the initial report");
    c.input(kUp, 200);
    require(!c.report(mid, 220), "do not show an unchanged interior value");
    require(c.report(higher, 245), "use the actual level after turning the knob");
    require(!c.report(mid, 250), "ignore a report in the opposite direction");
    require(!c.report(max, 551), "ignore post-window source changes");
    c.input(kUp, 600);
    c.input(kUp, 601);
    require(c.report(max, 645), "same endpoint still shows after user input");
    require(!c.report(max, 646), "duplicate endpoint report is not a second event");
    c.input(kUp, 700);
    require(c.report(max, 745), "a further attempt at the maximum shows again");
    c.input(kDown, 810);
    require(c.report(min, 870), "wheel adjustment can show the minimum");
    popup();
    puts("volume event OK");
}
