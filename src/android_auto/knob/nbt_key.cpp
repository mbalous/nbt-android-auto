// nbt_key - TEST TOOL: observe iDrive controller messages and inspect MOST audio sources.
//
//   nbt_key --watch [N]     print every E5 message for N s (default 15)
//   nbt_key source [N]      2026-11-13 TEST: ask the audio source master for the current source and print every
//                           FBlock 03 message for N s (default 5). Source status as seen on the car: 100E -> HMI,
//                           03/00 fkt C03 op Status, 5 bytes, byte 3 = source (BB AUX, C7 Bluetooth, 01 radio). Sends
//                           (a) Get 03/00 C03 and (b) a notification registration 03/00 fkt 001 {01, our id, 0C 03},
//                           both to 100E from our own device id, so the answer comes back to us. Reads only.
//   nbt_key cm <fkt> <op> [hex bytes...]   2026-11-17 TEST: send one ConnectionMaster message (03/00) to 100E from our
//                           own device id and print every FBlock 03 answer for 2 s. MOST error answers (op F) are
//                           decoded (05 = wrong length, 06 = parameter n wrong, ...). For finding the source switch
//                           command: the HMI sends 03/00 fkt 053 op 6 (StartResultAck) to 100E on every switch.
//                           ConnectionMaster methods (car 2026-11-18; HmiMain3D CPxyConnectionMaster method table):
//                             053 BuildHighSyncConnection   {handle hi, lo, connection hi, lo}  (4 bytes; 5 = error 05)
//                             054 RemoveHighSyncConnection  {handle hi, lo, connection hi, lo}
//                             C03 HighSyncConnectionTable   status: {00 00} then per connection {id hi, lo, state}
//                             C05 HighSyncConnectionControl (not used)
//                           state 00 = playing, 04 = muted by an interrupting connection. Examples:
//                             cm 053 6 00 10 00 bb   AUX as the main source
//                             cm 053 6 00 11 00 b8   browser (interrupting: the main source is muted, input_stereo_3
//                                                    is heard; the steering wheel still acts on the main source)
//                             cm 054 6 00 12 00 b8   remove the browser connection again (main source back)
// Needs LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib (DSI library).
#include "most/client.hpp"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

namespace {
volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }
long long nowMs() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
long long g_t0 = 0;

void onE5(const nbt::most::View& m, void*) {
    printf("%6lld ms  E5/%02X fkt=%03X op=%X src=%04X dst=%04X len=%u:", nowMs() - g_t0, m.inst, m.fkt, m.op, m.src, m.dst,
           (unsigned)m.len);
    for (size_t i = 0; i < m.len && i < 16; ++i) printf(" %02x", m.data[i]);
    printf("\n");
}

void onFb03(const nbt::most::View& m, void*) {
    printf("%6lld ms  03/%02X fkt=%03X op=%X src=%04X dst=%04X len=%u:", nowMs() - g_t0, m.inst, m.fkt, m.op, m.src, m.dst,
           (unsigned)m.len);
    for (size_t i = 0; i < m.len && i < 16; ++i) printf(" %02x", m.data[i]);
    if (m.fkt == 0xC03 && m.len >= 5) printf("   <- source %02X%s", m.data[3], m.data[3] == 0xBB ? " (AUX)" : "");
    if (m.op == 0xF && m.len >= 1) {
        static const char* const names[] = { "?", "FBlock not available", "instance not available", "function not available",
                                             "op type not available", "invalid length", "parameter wrong/out of range",
                                             "parameter not available" };
        printf("   <- ERROR %02X %s", m.data[0], m.data[0] < 8 ? names[m.data[0]] : "");
        if ((m.data[0] == 6 || m.data[0] == 7) && m.len >= 2) printf(" (parameter %u)", m.data[1]);
    }
    printf("\n");
}

nbt::most::Msg fb03Msg(uint16_t src, uint16_t fkt, uint8_t op, const uint8_t* d, size_t n) {
    nbt::most::Msg m;
    m.txType = 0; m.varTag = 1; m.varVal = 0;
    m.dst = 0x100E; m.src = src; m.fblock = 0x03; m.inst = 0x00; m.fkt = fkt; m.opType = op; m.hdrTag = 0xFFFFu;
    m.data.assign(d, d + n);
    return m;
}

int usage() {
    printf("usage: nbt_key --watch [seconds] | nbt_key source [seconds] |"
           " nbt_key cm <fkt hex> <op hex> [data hex bytes...]\n"
           "  cm 053 6 00 10 00 bb = build AUX, cm 053 6 00 11 00 b8 = build browser, cm 054 6 00 12 00 b8 = remove it\n");
    return 1;
}
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGTERM, onSignal); signal(SIGINT, onSignal); signal(SIGPIPE, SIG_IGN);
    if (argc < 2) return usage();
    const bool cm = !strcmp(argv[1], "cm");
    const bool watch = !strcmp(argv[1], "--watch"), source = !strcmp(argv[1], "source");
    if (!watch && !source && !cm) return usage();
    if (cm ? argc < 4 || argc > 4 + 32 : argc > 3) return usage();
    const int seconds = cm ? 2 : argc == 3 ? atoi(argv[2]) : (watch ? 15 : 5);

    static nbt::most::Client most;
    // the same device controller keys nbt_knob registers, so the E5 messages are delivered to us
    static const uint16_t keys[] = { 0xE510, 0xE503, 0xE505, 0xE512, 0xE514, 0xE501, 0xE502 };
    if (source || cm) {
        if (!most.addRoute(0x03, nbt::most::kAny, nbt::most::kAny, nbt::most::kAny, &onFb03, NULL)) return 3;
    } else if (!most.addRoute(0xE5, nbt::most::kAny, nbt::most::kAny, nbt::most::kAny, &onE5, NULL)) return 3;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) most.addDevCtrl(keys[i]);
    g_t0 = nowMs();
    if (!most.start("NBTPROJ_KEY")) { printf("DSI start failed\n"); return 3; }
    for (int w = 0; w < 50 && most.state() != nbt::most::kUp && !g_stop; ++w) usleep(100000);
    if (most.state() != nbt::most::kUp) { printf("MOST link not up\n"); return 3; }
    printf("our device id %04X\n", most.deviceId());

    if (source) {
        const uint16_t me = (uint16_t)most.deviceId();
        printf("Get 03/00 C03 -> 100E: %s\n", most.send(fb03Msg(me, 0xC03, 0x1, NULL, 0)) ? "sent" : "FAILED");
        usleep(500000);
        const uint8_t reg[5] = { 0x01, (uint8_t)(me >> 8), (uint8_t)me, 0x0C, 0x03 };
        printf("notification 03/00 001 {01 %04X 0C03} -> 100E: %s\n", me,
               most.send(fb03Msg(me, 0x001, 0x0, reg, 5)) ? "sent" : "FAILED");
    }
    if (cm) {
        const unsigned fkt = (unsigned)strtoul(argv[2], 0, 16) & 0xFFF, op = (unsigned)strtoul(argv[3], 0, 16) & 0xF;
        uint8_t d[32];
        size_t n = 0;
        for (int i = 4; i < argc; ++i) d[n++] = (uint8_t)strtoul(argv[i], 0, 16);
        printf("03/00 fkt=%03X op=%X len=%u -> 100E:", fkt, op, (unsigned)n);
        for (size_t i = 0; i < n; ++i) printf(" %02x", d[i]);
        printf("  %s\n", most.send(fb03Msg((uint16_t)most.deviceId(), (uint16_t)fkt, (uint8_t)op, d, n)) ? "sent" : "FAILED");
    }
    const long long end = nowMs() + seconds * 1000LL;
    while (!g_stop && nowMs() < end) usleep(20000);
    fflush(stdout);
    _exit(0);   // as the other MOST tools: no DSI teardown races
}
