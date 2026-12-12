#include "../volume_event.hpp"

#include <stdio.h>
#include <stdlib.h>

using namespace volume_event;

static void require(bool value, const char* message) {
    if (!value) {
        fprintf(stderr, "%s\n", message);
        exit(1);
    }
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
    puts("volume event OK");
}
