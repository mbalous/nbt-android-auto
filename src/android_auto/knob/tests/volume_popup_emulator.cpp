// Guest fixture only: libnbtgl is supplied by BMW-NBT-Emulator, never by the car package.
#include "../volume_popup.hpp"
#include "../volume_popup_draw.hpp"

#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

namespace {
const int kWidth = 1280, kHeight = 480, kPopupHeight = 56;
const char* const kGainFile = "/fs/ram3/nbt-aa-native/volume";
using volume_popup::Rect;

struct Bridge {
    void (*enable)(unsigned);
    void (*scissor)(int, int, int, int);
    void (*clearColor)(float, float, float, float);
    void (*clear)(unsigned);
    unsigned (*swap)(void*, void*);
    unsigned (*makeCurrent)(void*, void*, void*, void*);
    unsigned (*place)(void*, int, int, int, unsigned);
    unsigned (*terminate)(void*);
    void* display;
    void* context;
    void* projection;
    void* popup;
    void* popupWindow;
    int height;

    void bind(void* surface, int surfaceHeight);
};

void check(bool valid, const char* message) {
    if (!valid) {
        fprintf(stderr, "VOLUME_POPUP_FAIL %s\n", message);
        exit(1);
    }
}

void Bridge::bind(void* surface, int surfaceHeight) {
    check(makeCurrent(display, surface, surface, context) != 0, "bind emulator window");
    height = surfaceHeight;
}

template<typename T> T symbol(void* lib, const char* name) {
    void* address = dlsym(lib, name);
    check(address != 0, name);
    return reinterpret_cast<T>(address);
}

Bridge graphics() {
    check(setenv("GLBRIDGE_W", "1280", 1) == 0 && setenv("GLBRIDGE_H", "480", 1) == 0,
          "configure bridge dimensions");
    void* lib = dlopen("/boot/lib/libnbtgl.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) check(false, dlerror());
    Bridge bridge;
    bridge.display = symbol<void* (*)(void*)>(lib, "eglGetDisplay")(0);
    check(bridge.display && symbol<unsigned (*)(void*, int*, int*)>(lib, "eglInitialize")(
              bridge.display, 0, 0), "initialize emulator EGL");
    void* config = 0;
    check(symbol<unsigned (*)(void*, const int*, void**, int, int*)>(
              lib, "eglChooseConfig")(bridge.display, 0, &config, 1, 0) && config, "choose emulator EGL config");
    typedef void* (*CreateSurface)(void*, void*, void*, const int*);
    bridge.context = symbol<CreateSurface>(lib, "eglCreateContext")(bridge.display, config, 0, 0);
    void* (*proc)(const char*) = symbol<void* (*)(const char*)>(lib, "eglGetProcAddress");
    void* (*newWindow)(int, int) = reinterpret_cast<void* (*)(int, int)>(proc("nbtCreateWindow"));
    bridge.place = reinterpret_cast<unsigned (*)(void*, int, int, int, unsigned)>(proc("nbtPlaceWindow"));
    check(newWindow && bridge.place && bridge.context, "emulator native window provider is required");
    CreateSurface create = symbol<CreateSurface>(lib, "eglCreateWindowSurface");
    void* projectionWindow = newWindow(kWidth, kHeight);
    bridge.popupWindow = newWindow(kWidth, kPopupHeight);
    bridge.projection = create(bridge.display, config, projectionWindow, 0);
    bridge.popup = create(bridge.display, config, bridge.popupWindow, 0);
    check(bridge.projection && bridge.popup && bridge.projection != bridge.popup, "create independent EGL surfaces");
    check(bridge.place(projectionWindow, 0, 0, 0, 1) != 0, "show projection window");
    bridge.makeCurrent = symbol<unsigned (*)(void*, void*, void*, void*)>(lib, "eglMakeCurrent");
    bridge.terminate = symbol<unsigned (*)(void*)>(lib, "eglTerminate");
    bridge.enable = symbol<void (*)(unsigned)>(lib, "glEnable");
    bridge.scissor = symbol<void (*)(int, int, int, int)>(lib, "glScissor");
    bridge.clearColor = symbol<void (*)(float, float, float, float)>(lib, "glClearColor");
    bridge.clear = symbol<void (*)(unsigned)>(lib, "glClear");
    bridge.swap = symbol<unsigned (*)(void*, void*)>(lib, "eglSwapBuffers");
    bridge.bind(bridge.projection, kHeight);
    bridge.enable(0x0c11); // GL_SCISSOR_TEST
    return bridge;
}

void fill(void* context, const Rect& rect, unsigned color) {
    Bridge& bridge = *static_cast<Bridge*>(context);
    bridge.scissor(rect.x, bridge.height - rect.y - rect.h, rect.w, rect.h);
    bridge.clearColor(((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f,
                      (color & 255) / 255.0f, 1.0f);
    bridge.clear(0x4000); // GL_COLOR_BUFFER_BIT
}

long long now() {
    timespec t;
    check(clock_gettime(CLOCK_MONOTONIC, &t) == 0, "monotonic clock");
    return static_cast<long long>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

bool readEvent(volume_popup::Event& event) {
    char record[29];
    FILE* file = fopen(volume_event::kFile, "r");
    if (!file) {
        check(errno == ENOENT, "open nbt_knob volume event");
        return false;
    }
    const size_t size = fread(record, 1, sizeof(record), file);
    check(!ferror(file) && fclose(file) == 0, "read nbt_knob volume event");
    check(volume_popup::parse(record, size, event), "parse nbt_knob volume event");
    return true;
}

void request(const char* name) {
    printf("VOLUME_POPUP_INPUT %s\n", name);
    fflush(stdout);
}

void expectReportOnly() {
    request("report-only");
    const long long deadline = now() + 8000;
    bool received = false;
    do {
        FILE* file = fopen(kGainFile, "r");
        if (file) {
            unsigned gain = 0;
            received = fscanf(file, "%u", &gain) == 1 && gain == 12;
            check(fclose(file) == 0, "close nbt_knob gain file");
        } else check(errno == ENOENT, "open nbt_knob gain file");
        if (!received) usleep(10000);
    } while (!received && now() < deadline);
    check(received, "report-only: nbt_knob did not receive the MOST level");
    volume_popup::Event event;
    check(!readEvent(event), "report-only: nbt_knob published a popup without a volume control");
}

long long expectEvent(const char* name, unsigned level) {
    const long long began = now(), deadline = began + 5000;
    request(name);
    do {
        volume_popup::Event event;
        if (readEvent(event) && event.timestamp >= began &&
            event.level.value == level && event.level.maximum == 40) {
            printf("VOLUME_POPUP_EVENT %s %lld %u %u\n", name, event.timestamp,
                   event.level.value, event.level.maximum);
            return event.timestamp;
        }
        usleep(10000);
    } while (now() < deadline);
    check(false, name);
    return -1;
}

void frame(Bridge& bridge, volume_popup::State& state, unsigned stage,
           bool projection, bool centered, bool enabled, int expected) {
    volume_popup::Event event;
    const bool present = readEvent(event);
    const long long stamp = now();
    state.update(stamp, projection && enabled, present ? &event : 0);
    unsigned percent = 0;
    const bool shown = state.current(stamp, percent);
    check(expected < 0 ? !shown : shown && percent == static_cast<unsigned>(expected), "unexpected popup state");
    const Rect screen = {0, 0, kWidth, kHeight};
    const Rect viewport = centered ? Rect{240, 0, 800, kHeight} : screen;
    const Rect marker = {0, 0, 4, 4};
    if (shown) {
        bridge.bind(bridge.popup, kPopupHeight);
        bridge.scissor(0, 0, kWidth, kPopupHeight);
        bridge.clearColor(0, 0, 0, 0);
        bridge.clear(0x4000);
        volume_popup::draw(fill, &bridge, viewport, percent);
        check(bridge.swap(bridge.display, bridge.popup) != 0, "present overlay pixels");
    }
    check(bridge.place(bridge.popupWindow, 0, 0, 1, shown) != 0, "set popup window visibility");
    if (stage != 4) {
        bridge.bind(bridge.projection, kHeight);
        fill(&bridge, screen, projection ? 0x000000 : 0x272038);
        if (projection) {
            fill(&bridge, viewport, 0x183656);
            const Rect stripe = {viewport.x, 120, viewport.w, 60};
            fill(&bridge, stripe, 0x287a54);
            if (!centered) {
                const Rect tile = {stage == 3 ? 116 : 100, 200, 8, 8};
                fill(&bridge, tile, 0xffffff);
            }
        }
        fill(&bridge, marker, (stage << 16) | 0x55aa);
        check(bridge.swap(bridge.display, bridge.projection) != 0, "present projection window");
    }
    // At expiry leave the lower window's stage-3 pixels untouched.
    printf("VOLUME_POPUP_STAGE %u %lld\n", stage, stamp);
    fflush(stdout);
    usleep(750000);
}
}

int main() {
    Bridge bridge = graphics();
    volume_popup::State state;
    expectReportOnly();
    frame(bridge, state, 1, true, false, true, -1);
    expectEvent("wheel-up", 10);
    frame(bridge, state, 2, true, false, true, 25);
    const long long changed = expectEvent("dashboard-up", 30);
    printf("VOLUME_POPUP_ADJUSTMENT %lld\n", changed);
    frame(bridge, state, 3, true, false, true, 75);
    while (now() - changed < 2000) usleep(20000);
    frame(bridge, state, 4, true, false, true, -1);
    expectEvent("maximum", 40);
    frame(bridge, state, 5, true, true, true, 100);
    frame(bridge, state, 6, false, true, true, -1);
    expectEvent("hidden", 20);
    frame(bridge, state, 7, true, true, true, -1);
    expectEvent("minimum", 0);
    frame(bridge, state, 8, true, true, true, 0);
    expectEvent("disabled", 10);
    frame(bridge, state, 9, true, true, false, -1);
    check(bridge.terminate(bridge.display) != 0, "release emulator windows");
    puts("VOLUME_POPUP_PASS");
}
