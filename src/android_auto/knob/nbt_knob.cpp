// nbt_knob - iDrive controller -> Android Auto key events for the original NBT (in the installed package, car-proven
// since 2026-11-07).
//
// It registers one DSI client on the MOST server and receives COPIES of controller status messages.
// iDrive still receives the original events; selected controller and source commands are also sent.
// The MOST/DSI client and the decoder are the NBT-AAD reference code (src/android_auto/knob/ref, PolyForm Noncommercial,
// notices kept), adapted for this NBT: libsys_dsi_colibry.so.3, MOSTSubSystemIntel.DSYSMOSTServer 4.4.
//
// Mapping wanted by the user (2026-11-06):
//   turn            -> AA rotary (keycode 65536, delta)   = focus forward / back in Android Auto
//   tilt up/down/left/right -> DPAD_UP/DOWN/LEFT/RIGHT (19..22)
//   push            -> DPAD_CENTER (23)
//   BACK key        -> BACK (4)
//   MENU, OPTION, COM, MEDIA, NAV, MAP -> NOT forwarded: they stay with iDrive (they leave the Android Auto page)
// Each event is one text line written to the FIFO the AA session reads (nbt_android_auto --capture-video, live mode):
//   "R <keycode> <delta>\n"   or   "K <keycode> <1 down|0 up>\n"
// While /fs/ram3/nbt-aa-hidden exists (Android Auto page not on screen) presses are not forwarded; releases always are,
// so the phone never keeps a key held down.
//
// The HMI's fullscreen TerminalUI takes the controller. Short BACK goes to the phone; long BACK and MENU are
// handed back to iDrive after the plugin leaves fullscreen. Holding BACK while hidden requests projection.
//
// Steering wheel roller (2026-11-12, user: phone audio over AUX, so the wheel's skip buttons did nothing): MOST FBlock
// 0x15 instance 02, op Status, src 3002, one byte each (car trace 2026-11-12, every message arrives twice, once per HMI
// receiver):
//   fkt C30  0x80 = one step up, 0x7e = one step down, 0x7f = no step (also sent with every press)
//   fkt C31  01 pressed, 00 released
// Startup NEXT (user 2026-11-17: once per start, Android Auto skipped to the next song; knob.log of that boot showed one
// WHEEL_UP ~30-60 s after start with nobody touching the roller): the first C30 after nbt_knob starts is a status
// report, not a turn, and is only taken as the baseline now; and only 0x80 / 0x7e count as one step (before, any value
// above / below 0x7f did). The raw value is logged.
// Phone list (user 2026-11-17: the roller also skipped songs while scrolling the contact list opened with the steering
// wheel phone button). Car trace 2026-11-17: the phone button = 15/02 fkt 400 (01 pressed, 00 released); nothing on MOST
// marks the list closing. So after the phone button the roller stays with iDrive until it has been still for
// NBT_LIST_HOLD_S seconds (default 4, the list's own timeout: user 2026-11-17, it closes 4 s after the last turn;
// every step inside the list restarts the time). 0 = off.
// Forwarded as Android Auto media keys, also while the Android Auto page is not on screen: up -> PREVIOUS 88,
// down -> NEXT 87, press -> PLAY_PAUSE 85. Override / switch off with NBT_WHEEL_UP / _DOWN / _PUSH = keycode / 0.
// iDrive still gets the roller too.
// 2026-11-13 (user): only while the audio source is AUX (the phone's audio); on Bluetooth / radio the roller is left to
// iDrive alone. Source from the C03 status below (asked for at start); still unknown = treated as AUX.
// NBT_WHEEL_AUX_ONLY=0: always forward, as before.
//
// Request the first running session of a boot to be shown.
//
// Pause on source change (2026-11-12, user: phone audio over AUX; music should stop when iDrive switches away from AUX).
// Car trace 2026-11-12 (AUX -> Bluetooth -> AUX -> Radio -> AUX): on every source switch 100E sends FBlock 03 inst 00
// fkt C03 op Status to the HMI (and 2011 / 2038): first "00 00" (2 bytes, the old source off), then 5 bytes with the new
// source in byte 3: BB = AUX, C7 = Bluetooth audio, 01 = radio. When the source leaves AUX while Android Auto runs,
// nbt_knob sends PLAY_PAUSE (85) to the phone; when it comes back to AUX and that pause was ours, PLAY_PAUSE again.
// Not MEDIA_PAUSE 127 / MEDIA_PLAY 126: car 2026-11-13, after a 127 the phone dropped the session and reconnected; 85 is
// the key the steering wheel push has sent without trouble. Drawback: 85 toggles, so music that was already paused when
// AUX was left starts (unheard, the source is not AUX) and is paused again on the way back. So the key goes out only
// while the phone reports "playing": the session writes the phone's media state to /fs/ram3/nbt-aa-media (2 = playing,
// 3 = paused, car 2026-11-13; written by aa_video_capture.cpp); no file = unknown = as before.
// Current source at start (car 2026-11-17, nbt_key source): a Get of 03/00 C03 is refused (Error 05), but a
// notification registration with 100E (03/00 fkt 001 Set {01, our device id, 0C 03}) is answered at once with the
// current C03 status, and later switches come to us as well. nbt_knob registers whenever its MOST link comes up and
// clears the registration (02 ...) when it ends normally.
// Source switch (car 2026-11-17, nbt_key cm): 03/00 fkt 053 op StartResultAck to 100E, data {handle hi, handle lo,
// source hi, source lo}: "00 10 00 bb" switched the car to AUX (C03 to the HMI, then ResultAck "00 10"); with 2 or 3
// bytes 100E answers ErrorAck "06 01" (parameter 1 wrong). No HMI page change, the picture stays.
// Play -> AUX (user 2026-11-17): when the phone's media state changes to playing (2) while a session runs and the known
// source is not AUX, nbt_knob switches the source to AUX that way. Only on the change to "playing" (session start with
// autoplay, play on the phone / wheel / in Android Auto), so leaving AUX while music plays is not undone.
// NBT_PLAY_AUX=0 off.
// NBT_AUX_SOURCE = source byte of AUX (hex, default BB), NBT_AUX_PAUSE=0 off, NBT_AUX_RESUME=0 pause only.
// 2026-11-18: with Android Auto sound in the car (aa_media_out) native_service sets NBT_AUX_SOURCE=f6 (main source
// f6, io-amp input input_stereo_1): the legacy names above refer to f6. iDrive's own AUX stays factory.
// NAV belongs to iDrive; it does not bring Android Auto forward or control phone playback.
//
// usage: nbt_knob --probe                 only dlopen the DSI library and resolve its symbols (no connection)
//        nbt_knob [--seconds N] [--fifo PATH]   observe and forward (default FIFO /fs/ram3/nbt-aa-native/input.fifo)
// Environment: NBT_MOST_ROLE / NBT_MOST_MAJOR / NBT_MOST_MINOR, NBT_DSI_LIB, NBT_KNOB_INST, NBT_KNOB_CCS_INST,
//              NBT_KNOB_INVERT=1, NBT_KEY_<MENU|BACK|OPTIONS|COM|MEDIA|NAV|MAP>=keycode (0 = keep for iDrive)
#include "most/client.hpp"
#include "car/ccs_config.hpp"
#include "car/ccs_input.hpp"
#include "terminal_keys.hpp"
#include "car/ptt.hpp"
#include "interruption.hpp"
#include "../voice_session.hpp"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#ifndef NBT_AA_STATE_FILE
#define NBT_AA_STATE_FILE "/fs/ram3/nbt-aa-state"
#endif
#ifndef NBT_AA_MEDIA_FILE
#define NBT_AA_MEDIA_FILE "/fs/ram3/nbt-aa-media"
#endif
#ifndef NBT_AA_SOURCE_FILE
#define NBT_AA_SOURCE_FILE "/fs/ram3/nbt-aa-source"
#endif
#ifndef NBT_AA_PROMPT_REQ
#define NBT_AA_PROMPT_REQ "/fs/ram3/nbt-aa-prompt"
#define NBT_AA_PROMPT_READY "/fs/ram3/nbt-aa-prompt-ready"
#endif
#ifndef NBT_AA_HIDDEN_FILE
#define NBT_AA_HIDDEN_FILE "/fs/ram3/nbt-aa-hidden"
#endif
#ifndef NBT_AA_LEAVE_FILE
#define NBT_AA_LEAVE_FILE "/fs/ram3/nbt-aa-leave"
#endif
#ifndef NBT_AA_TUI_KEY
#define NBT_AA_TUI_KEY "/fs/ram3/nbt-aa-tuikey"
#define NBT_AA_REKEY "/fs/ram3/nbt-aa-rekey"
#define NBT_AA_SHOW "/fs/ram3/nbt-aa-show"
#endif
#ifndef NBT_AA_PDC_MENU
#define NBT_AA_PDC_MENU "/fs/ram3/nbt-aa-pdc-menu"
#define NBT_AA_PDC_MENU_ACK "/fs/ram3/nbt-aa-pdc-menu-ack"
#define NBT_AA_PDC_MENU_ACK_TMP "/fs/ram3/nbt-aa-pdc-menu-ack.tmp"
#define NBT_AA_PDC_STATUS "/fs/ram3/nbt-aa-pdc"
#endif

namespace {
volatile sig_atomic_t g_stop = 0;
bool g_inputEnabled = true;
void onSignal(int) { g_stop = 1; }
const char* g_fifo = "/fs/ram3/nbt-aa-native/input.fifo";
int g_fd = -1;
pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
unsigned g_sent = 0, g_dropped = 0;
bool g_wePaused = false;        // the last pause came from us (resume only then)
pthread_mutex_t g_interruptMx = PTHREAD_MUTEX_INITIALIZER;
nbt::Interruption g_interruption;
nbt::car::PttTracker g_bmwVoiceButton;
int g_interruptAuxState = -1;
long long g_interruptNext = 0;

bool forward(const char* line, size_t n) {
    // DSI callback thread: never block (non-blocking FIFO, a full or absent reader just drops the event)
    pthread_mutex_lock(&g_mx);
    if (g_fd < 0) g_fd = open(g_fifo, O_WRONLY | O_NONBLOCK);
    const bool sent = g_fd >= 0 && write(g_fd, line, n) == (ssize_t)n;
    if (sent) ++g_sent;
    else {
        ++g_dropped;
        if (g_fd >= 0 && errno != EAGAIN) { close(g_fd); g_fd = -1; }
    }
    pthread_mutex_unlock(&g_mx);
    return sent;
}

void interruptUserAction() {
    g_wePaused = false;
    pthread_mutex_lock(&g_interruptMx);
    g_interruption.userAction();
    pthread_mutex_unlock(&g_interruptMx);
}

long long nowMs() { struct timespec t; if (clock_gettime(CLOCK_MONOTONIC, &t)) return -1; return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

// Controller addresses and counter are only learned from observed messages.
pthread_mutex_t g_backMx = PTHREAD_MUTEX_INITIALIZER;
uint16_t g_ccsSrc = 0, g_ccsDst = 0;
uint8_t g_ccsCounter = 0;
bool g_counterKnown = false;
uint16_t g_ownDevice = 0;
TerminalKeys g_terminalKeys;
uint8_t g_rekey = 0;
bool g_rekeyReady = false;
long long g_rekeyAt = 0;
bool sessionRunning();

bool filterController(const nbt::most::View& m, void*) {
    pthread_mutex_lock(&g_backMx);
    // The MOST server can return a transmitted C20 with this client's device as its source.
    const bool self=m.fblock==0xE5 && m.inst==1 && m.fkt==0xC20 && m.op==0xC &&
        g_ownDevice && m.src==g_ownDevice;
    if(!self && m.fblock==0xE5 && m.inst==1 && (m.fkt==0xC20||m.fkt==0xC10) && m.op==0xC &&
       m.len>=7 && m.data[2]!=0xFF && (!g_ownDevice || m.src!=g_ownDevice)){
        g_ccsSrc=m.src;g_ccsDst=m.dst;g_ccsCounter=m.data[2];g_counterKnown=true;
    }
    pthread_mutex_unlock(&g_backMx);
    return self;
}

uint8_t nextCounter(uint8_t c) { c = (uint8_t)(c + 1); return c == 0xFF ? 0 : c; }   // 0xFF = "ignore" (firmware)

nbt::most::Msg hardKeyMsg(uint16_t src, uint16_t dst, uint8_t counter, bool down, uint8_t bit) {
    nbt::most::Msg m;
    m.txType = 0; m.varTag = 1; m.varVal = 0;      // as nbt_hwvideo sends (vehicle-tested)
    m.dst = dst; m.src = src; m.fblock = 0xE5; m.inst = 0x01; m.fkt = 0xC20; m.opType = 0xC; m.hdrTag = 0xFFFFu;
    const uint8_t d[7] = { 0x01, 0x1D, counter, (uint8_t)(down ? 1 : 0), 0x00, 0x00, bit };
    m.data.assign(d, d + 7);
    return m;
}

// --- steering wheel roller -> media keys (see the header) ---
unsigned wheelKey(const char* name, unsigned dflt) {
    const char* v = getenv(name);
    return v && *v ? (unsigned)strtoul(v, 0, 10) : dflt;
}
unsigned g_wheelUp = 88, g_wheelDown = 87, g_wheelPush = 85;
bool g_wheelPushDown = false;
uint16_t g_wheelLastFkt = 0;
uint8_t g_wheelLastVal = 0;
long long g_wheelLastMs = 0;

void wheelKeyLine(unsigned key, int down, const char* what) {
    char line[48];
    const int n = snprintf(line, sizeof(line), "K %u %d\n", key, down);
    if (n <= 0 || n >= (int)sizeof(line)) return;
    printf("[Wheel->AA] %s %s", what, line);
    forward(line, (size_t)n);
}

unsigned g_auxSource = 0xBB;
int g_lastSource = -1;          // -1 unknown until the first status, -2 no main source (empty table)
bool g_wheelAuxOnly = true;

int lastSource() {
    pthread_mutex_lock(&g_interruptMx);
    const int source = g_lastSource;
    pthread_mutex_unlock(&g_interruptMx);
    return source;
}

bool wheelAllowed(const char* what) {
    const int source = lastSource();
    if (!g_wheelAuxOnly || source < 0 || source == (int)g_auxSource) return true;
    printf("[Wheel] %s ignored: source %02X is not the Android Auto source %02X\n", what, source, g_auxSource);
    return false;
}

long long g_listUntil = 0;      // roller for iDrive's phone list until then
unsigned g_listHoldMs = 4000;

void onWheel(const nbt::most::View& m, void*) {
    if (m.fkt == 0x400 && m.len >= 1 && m.data[0] == 1 && g_listHoldMs) {   // phone button pressed
        const bool copy = g_listUntil - (nowMs() + g_listHoldMs) > -200;   // the same press, once per HMI receiver
        g_listUntil = nowMs() + g_listHoldMs;
        if (!copy) printf("[Wheel] phone button: roller stays with iDrive (phone list) until %u s without a turn\n", g_listHoldMs / 1000);
        return;
    }
    if (m.len < 1 || (m.fkt != 0xC30 && m.fkt != 0xC31)) return;
    const uint8_t v = m.data[0];
    const long long t = nowMs();
    // the same message once per HMI receiver, ~1 ms apart: take the first copy only
    if (m.fkt == g_wheelLastFkt && v == g_wheelLastVal && t - g_wheelLastMs < 40) return;
    g_wheelLastFkt = m.fkt; g_wheelLastVal = v; g_wheelLastMs = t;
    static bool seenC30 = false;
    if (m.fkt == 0xC30 && !seenC30) {
        seenC30 = true;
        printf("[Wheel] first roller status %02x after start: baseline only, no key\n", v);
        return;
    }
    if (nowMs() < g_listUntil) {                                         // scrolling iDrive's phone list
        if (m.fkt == 0xC30) g_listUntil = nowMs() + g_listHoldMs;
        printf("[Wheel] %s %02x: phone list open, not for the phone\n", m.fkt == 0xC30 ? "roller" : "push", v);
        return;
    }
    if (m.fkt == 0xC30) {
        if (v != 0x80 && v != 0x7e && v != 0x7f) printf("[Wheel] roller value %02x: not one step, ignored\n", v);
        const unsigned key = v == 0x80 ? g_wheelUp : v == 0x7e ? g_wheelDown : 0;
        if (!key || !wheelAllowed(v > 0x7f ? "WHEEL_UP" : "WHEEL_DOWN")) return;
        interruptUserAction();
        wheelKeyLine(key, 1, v > 0x7f ? "WHEEL_UP" : "WHEEL_DOWN");
        wheelKeyLine(key, 0, v > 0x7f ? "WHEEL_UP" : "WHEEL_DOWN");
    } else if (g_wheelPush) {
        if (v == 1 && !g_wheelPushDown) { if (!wheelAllowed("WHEEL_PUSH")) return; interruptUserAction(); g_wheelPushDown = true; wheelKeyLine(g_wheelPush, 1, "WHEEL_PUSH"); }
        else if (v == 0 && g_wheelPushDown) { g_wheelPushDown = false; wheelKeyLine(g_wheelPush, 0, "WHEEL_PUSH"); }
    }
}

// --- pause / resume Android Auto when the audio source leaves / returns to AUX (see the header) ---
bool g_auxPause = true, g_auxResume = true;

bool sessionRunning() {
    char buf[160];
    FILE* f = fopen(NBT_AA_STATE_FILE, "r");
    if (!f) return false;
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, "state=running") != 0;
}

int mediaState() {   // 2 = playing, 3 = paused, 0 = unknown
    FILE* f = fopen(NBT_AA_MEDIA_FILE, "r");
    if (!f) return 0;
    int st = 0;
    if (fscanf(f, "%d", &st) != 1) st = 0;
    fclose(f);
    return st;
}

uint64_t runningSession() {
    FILE* f = fopen(NBT_AA_STATE_FILE, "r");
    if (!f) return 0;
    char line[160];
    bool running = false;
    unsigned pid = 0, session = 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strcmp(line, "state=running\n")) running = true;
        else if (sscanf(line, "pid=%u", &pid) == 1) {}
        else if (sscanf(line, "session=%u", &session) == 1) {}
    }
    fclose(f);
    if (!running || pid <= 1 || pid > INT_MAX || !session) return 0;
    if (kill((pid_t)pid, 0) && errno != EPERM) return 0;
    return ((uint64_t)pid << 32) | session;
}

void interruptLink(nbt::most::LinkState state, void*) {
    if (state == nbt::most::kUp) return;
    pthread_mutex_lock(&g_interruptMx);
    g_interruption.reset();
    g_bmwVoiceButton.reset();
    g_interruptAuxState = -1;
    g_lastSource = -1;
    pthread_mutex_unlock(&g_interruptMx);
    g_wePaused = false;
    if (unlink(NBT_AA_SOURCE_FILE) && errno != ENOENT) perror("[Source] cannot clear status on link loss");
}

void onBmwVoiceButton(const nbt::most::View& m, void*) {
    if (!m.len) return;
    pthread_mutex_lock(&g_interruptMx);
    const bool held = g_bmwVoiceButton.held();
    const nbt::car::PttTracker::Result result = g_bmwVoiceButton.feed(m.data[0], m.rxMs);
    if (held && result.kind == nbt::car::PttTracker::kReleasedShort)
        g_interruption.shortVoice(nowMs(), g_interruptAuxState);
    pthread_mutex_unlock(&g_interruptMx);
}

void interruptionIfNeeded() {
    const long long now = nowMs();
    if (now >= 0 && now < g_interruptNext) return;
    g_interruptNext = now + 100;
    const uint64_t session = runningSession();
    const int state = mediaState();
    const bool assistant = session && nbt::voiceMarkerLive();
    pthread_mutex_lock(&g_interruptMx);
    const nbt::Interruption::Action action = g_interruption.poll(now, session, (int)g_auxSource, state, assistant);
    if (action != nbt::Interruption::None) {
        const char* text = "K 85 1\nK 85 0\n";
        const bool sent = forward(text, strlen(text));
        if (action == nbt::Interruption::Pause) g_interruption.pauseSent(sent);
        fprintf(stderr, "[Interruption] %s %s\n", action == nbt::Interruption::Pause ? "pause" : "resume",
                sent ? "sent" : "failed");
    }
    pthread_mutex_unlock(&g_interruptMx);
}

// registers (set) / clears our notification for the source status with the source master 100E
bool sourceNotification(nbt::most::Client& most, bool set) {
    const uint16_t me = (uint16_t)most.deviceId();
    nbt::most::Msg m;
    m.txType = 0; m.varTag = 1; m.varVal = 0;
    m.dst = 0x100E; m.src = me; m.fblock = 0x03; m.inst = 0x00; m.fkt = 0x001; m.opType = 0x0; m.hdrTag = 0xFFFFu;
    const uint8_t d[5] = { (uint8_t)(set ? 0x01 : 0x02), (uint8_t)(me >> 8), (uint8_t)me, 0x0C, 0x03 };
    m.data.assign(d, d + 5);
    const bool ok = most.send(m);
    printf("[Source] notification %s for %04X at 100E: %s\n", set ? "set" : "cleared", me, ok ? "sent" : "FAILED");
    return ok;
}

// one ConnectionMaster command to 100E (car 2026-11-18): fkt 053 BuildHighSyncConnection / 054 Remove..., op 6
// StartResultAck, data {handle hi, lo, connection hi, lo}. Returns the handle (0 = not sent).
unsigned connectionCmd(nbt::most::Client& most, unsigned fkt, unsigned conn) {
    static unsigned handle = 0x0100;
    handle = (handle + 1) & 0xFFFF;
    if (handle < 0x0100) handle = 0x0100;                         // keep clear of the HMI's small handles
    nbt::most::Msg m;
    m.txType = 0; m.varTag = 1; m.varVal = 0;
    m.dst = 0x100E; m.src = (uint16_t)most.deviceId(); m.fblock = 0x03; m.inst = 0x00; m.fkt = (uint16_t)fkt; m.opType = 0x6;
    m.hdrTag = 0xFFFFu;
    const uint8_t d[4] = { (uint8_t)(handle >> 8), (uint8_t)handle, (uint8_t)(conn >> 8), (uint8_t)conn };
    m.data.assign(d, d + 4);
    return most.send(m) ? handle : 0;
}

// asks the source master 100E to switch to `source` (ConnectionMaster 053, see the header)
bool requestSource(nbt::most::Client& most, unsigned source) {
    const unsigned handle = connectionCmd(most, 0x053, source);
    printf("[Source] switch to %02X requested (handle %04X): %s\n", source, handle, handle ? "sent" : "FAILED");
    return handle != 0;
}

// --- Android Auto prompts while another source plays (2026-11-18, aa_media_out) ---
// The session requests an interrupting browser connection while a prompt is pending. Use audioconn so an
// unanswered build or remove leaves a persistent cleanup marker for native_service rather than muting the radio.
const char* const kSourceFile = NBT_AA_SOURCE_FILE;
const char* const kPromptReq = NBT_AA_PROMPT_REQ;
const char* const kPromptReady = NBT_AA_PROMPT_READY;
unsigned g_promptConn = 0xB8;      // NBT_PROMPT_CONN (0 = off)
bool g_promptBuilt = false;        // route may be up until removal is confirmed
bool g_promptRemoving = false;
bool g_promptDisabled = false;
pid_t g_promptChild = 0;
long long g_promptNext = 0;

bool startPromptRoute(bool remove) {
    char conn[16];
    snprintf(conn, sizeof(conn), "0x%x", g_promptConn);
    pid_t pid = fork();
    if (pid < 0) { perror("[Prompt] fork audioconn"); return false; }
    if (!pid) {
        execl("./audioconn", "audioconn", remove ? "-r" : "-b", conn, (char*)0);
        perror("[Prompt] exec audioconn");
        _exit(127);
    }
    g_promptChild = pid;
    g_promptRemoving = remove;
    return true;
}

void promptRouteIfNeeded() {
    if (!g_promptConn) return;
    const long long now = nowMs();
    if (now < g_promptNext) return;
    g_promptNext = now + 50;
    const bool want = access(kPromptReq, F_OK) == 0 && sessionRunning();
    if (!want) g_promptDisabled = false;
    if (g_promptChild) {
        int status = 0;
        pid_t result = waitpid(g_promptChild, &status, WNOHANG);
        if (!result) return;
        if (result < 0) perror("[Prompt] waitpid audioconn");
        const bool ok = result > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        g_promptChild = 0;
        if (g_promptRemoving) {
            g_promptBuilt = !ok && access("audio-route.built", F_OK) == 0;
            if (!ok) {
                fprintf(stderr, "[Prompt] route removal failed; retrying cleanup\n");
                g_promptNext = now + 15000;
                return;
            }
        } else {
            g_promptBuilt = ok || access("audio-route.built", F_OK) == 0;
            if (ok && want) {
                if (FILE* f = fopen(kPromptReady, "w")) fclose(f);
                else perror("[Prompt] cannot signal route ready");
            } else if (!ok) {
                fprintf(stderr, "[Prompt] route build failed\n");
                g_promptDisabled = true;
            }
        }
    }
    if ((!want || g_promptDisabled || access("audio-route.failed", F_OK) == 0) && g_promptBuilt) {
        unlink(kPromptReady);
        if (!startPromptRoute(true)) g_promptNext = now + 15000;
    } else if (want && !g_promptBuilt && !g_promptDisabled && access("audio-route.failed", F_OK) != 0) {
        unlink(kPromptReady);
        if (!startPromptRoute(false)) g_promptNext = now + 15000;
    }
}

// 100E's answer to our build / remove: ResultAck (D) or ErrorAck (9, "06 nn" = parameter nn wrong, 42 not available)
void onSourceResult(const nbt::most::View& m, void*) {
    if ((m.fkt != 0x053 && m.fkt != 0x054) || m.len < 2 || m.data[0] == 0x00) return;  // handles below 0x0100: the HMI's
    const unsigned handle = (unsigned)m.data[0] << 8 | m.data[1];
    printf("[Source] %s handle %04X: %s", m.fkt == 0x053 ? "build" : "remove", handle,
           m.op == 0xD ? "done" : m.op == 0x9 ? "ERROR" : "?");
    for (size_t i = 2; i < m.len && i < 8; ++i) printf(" %02x", m.data[i]);
    printf("\n");
}

// Main audio sources: the connection IDs of category 01 in HmiMain3D's connection table (0x9877344, car 2026-11-18).
// The C03 table can list more than one connection: an interrupting one (traffic news, a prompt, the browser b8) sits
// next to the main source and mutes it. The source is the first main-source entry; none = -2 (car 2026-11-18: CD/DVD
// without a disc leaves the table empty, "00 00", so Android Auto music had no connection while nbt_knob still
// believed in F6 and NAV only toggled play / pause).
const uint16_t kMainSources[] = {
    0x001, 0x068, 0x062, 0x018, 0x020, 0x024, 0x027, 0x028, 0x086, 0x01b, 0x050, 0x053, 0x04d, 0x080, 0x07d,
    0x077, 0x09a, 0x09d, 0x0a0, 0x0b4, 0x0bb, 0x0be, 0x123, 0x0c1, 0x122, 0x1b0, 0x1b3, 0x088, 0x0c7, 0x150,
    0x153, 0x156, 0x159, 0x0ea, 0x0fc, 0x0ed, 0x0fd, 0x0f0, 0x0fe, 0x0f3, 0x0f6, 0x0f9, 0x1d0, 0x1d3, 0x1d6,
    0x0df, 0x100, 0x109, 0x110, 0x119, 0x124, 0x127, 0x12a, 0x12d, 0x200, 0x209, 0x20f, 0x212, 0x10c, 0x11c,
    0x20c, 0x2a0, 0x2a3, 0x166, 0x169, 0x16c, 0x16f, 0x071, 0x220, 0x221
};
bool isMainSource(unsigned id) {
    for (size_t i = 0; i < sizeof(kMainSources) / sizeof(kMainSources[0]); ++i)
        if (kMainSources[i] == id) return true;
    return false;
}

void onSource(const nbt::most::View& m, void*) {
    if (m.fkt != 0xC03) return;
    if (m.len < 2 || (m.len - 2) % 3 || m.len > 2 + 3 * 128) {
        fprintf(stderr, "[Interruption] malformed source table; discarding interruption state\n");
        interruptLink(nbt::most::kDetached, 0);
        return;
    }
    // {00 00} then per connection {id hi, id lo, state}: state 00 playing, 04 muted by an interrupting connection
    int s = -2, auxState = -1;
    bool call = false, other = false;
    for (size_t i = 2; i + 2 < (size_t)m.len; i += 3) {
        const unsigned id = (unsigned)m.data[i] << 8 | m.data[i + 1];
        if (id == g_auxSource) auxState = m.data[i + 2];
        if (isMainSource(id)) { if (s == -2) s = (int)id; }
        else if (id == 0x090) call = true;
        else if (id != 0xb8) other = true;
    }
    pthread_mutex_lock(&g_interruptMx);
    g_interruptAuxState = auxState;
    g_interruption.source(s, auxState, call, other, nowMs());
    const bool interruption = g_interruption.holding();
    const int prev = g_lastSource;
    g_lastSource = s;
    pthread_mutex_unlock(&g_interruptMx);
    if (interruption) g_wePaused = false;
    if (s == prev) return;                                // the same status once per receiver
    printf("[Source] %02X -> %02X (table:", prev < 0 ? 0xFF : prev, s < 0 ? 0xFF : s);
    for (size_t i = 2; i < m.len && i < 26; ++i) printf(" %02x", m.data[i]);
    printf(")\n");
    if (FILE* f = fopen(NBT_AA_SOURCE_FILE ".tmp", "w")) {
        const bool written = (s >= 0 ? fprintf(f, "%04x\n", s) : fputs("none\n", f)) >= 0;
        const bool closed = fclose(f) == 0;
        if (!written || !closed || rename(NBT_AA_SOURCE_FILE ".tmp", kSourceFile)) {
            fprintf(stderr, "[Source] cannot publish source status\n");
            unlink(NBT_AA_SOURCE_FILE ".tmp");
            if (unlink(kSourceFile) && errno != ENOENT) perror("[Source] cannot invalidate source status");
        }
    } else {
        perror("[Source] cannot open source status");
        if (unlink(kSourceFile) && errno != ENOENT) perror("[Source] cannot invalidate source status");
    }
    if (!g_auxPause || prev == -1 || interruption) return;
    if (prev == (int)g_auxSource && s != (int)g_auxSource) {
        const int st = mediaState();
        g_wePaused = sessionRunning() && st != 3;          // already paused: nothing to do, nothing to resume
        printf("[Source] Android Auto source %02X left, phone media state %d\n", g_auxSource, st);
        if (g_wePaused) { wheelKeyLine(85, 1, "AUX_LEFT_PAUSE"); wheelKeyLine(85, 0, "AUX_LEFT_PAUSE"); }
    } else if (s == (int)g_auxSource && g_wePaused) {
        g_wePaused = false;
        const int st = mediaState();
        printf("[Source] back on the Android Auto source %02X, phone media state %d\n", g_auxSource, st);
        if (g_auxResume && sessionRunning() && st != 2) { wheelKeyLine(85, 1, "AUX_BACK_PLAY"); wheelKeyLine(85, 0, "AUX_BACK_PLAY"); }
    }
}

bool g_favDone = false;          // once per service life
long long g_favNextCheck = 0;
const char* const kFavDone = "/fs/ram3/nbt-aa-fav-done";                          // once per boot

// main thread, every 200 ms until done: the service's public state
// --- phone starts playing while the source is not AUX: switch the source to AUX (see the header) ---
bool g_playAux = true;
int g_prevMedia = -1;           // -1 = not read yet (the first read is only the starting point)
long long g_mediaNextCheck = 0;

bool mediaStartedPlaying(int state, bool voice) {
    const int previous = g_prevMedia;
    g_prevMedia = state;
    return !voice && previous >= 0 && state == 2 && previous != 2;
}

void playSwitchIfNeeded(nbt::most::Client& most) {
    if (!g_playAux) return;
    const long long now = nowMs();
    if (now < g_mediaNextCheck) return;
    g_mediaNextCheck = now + 200;
    const bool running = sessionRunning();
    pthread_mutex_lock(&g_interruptMx);
    const bool interrupted = g_interruption.holding();
    pthread_mutex_unlock(&g_interruptMx);
    if (!mediaStartedPlaying(mediaState(), interrupted || (running && nbt::voiceMarkerLive()))) return;
    const int source = lastSource();
    if (source == -1 || source == (int)g_auxSource || !running) return;   // -2 (no source): switch
    printf("[Source] phone plays while the source is %02X\n", source < 0 ? 0xFF : source);
    requestSource(most, g_auxSource);
}

void favouritesIfNeeded() {
    if (g_favDone) return;
    const long long now = nowMs();
    if (now < g_favNextCheck) return;
    g_favNextCheck = now + 200;                     // native_service writes "running" as soon as a session starts
    char buf[160];
    FILE* f = fopen("/fs/ram3/nbt-aa-state", "r");
    if (!f) return;
    const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    if (!strstr(buf, "state=running")) return;
    if (access(kFavDone, F_OK) == 0) { g_favDone = true; return; }
    if (FILE* s = fopen("/fs/ram3/nbt-aa-show", "w")) fclose(s);
    else { perror("[Knob] first session show request"); return; }
    if (FILE* m = fopen(kFavDone, "w")) fclose(m);
    else { perror("[Knob] first session marker"); return; }
    g_favDone = true;
    printf("[Knob] first session: Android Auto to the front (show request)\n");
}

bool writeKeyFlag(const char* path) {
    int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0644);
    if(fd<0){perror("[Knob] key handoff flag");return false;}
    if(close(fd)){perror("[Knob] key handoff close");return false;}
    return true;
}

// Called with g_backMx held. Sending MOST commands remains on the main thread.
void terminalAction(int action) {
    if(action & TerminalKeys::CANCEL){
        if(g_rekey)printf("[Knob] key handoff cancelled\n");
        g_rekey=0;g_rekeyReady=false;
        unlink(NBT_AA_TUI_KEY);unlink(NBT_AA_REKEY);
    }
    if(action & TerminalKeys::SHOW)writeKeyFlag(NBT_AA_SHOW);
    if(action & (TerminalKeys::LEAVE_BACK|TerminalKeys::LEAVE_MENU)){
        if(g_rekey){fprintf(stderr,"[Knob] key handoff already pending\n");return;}
        if(!g_ccsSrc||!g_ccsDst||!g_counterKnown){
            fprintf(stderr,"[Knob] key handoff unavailable: controller address/counter unknown\n");
            return;
        }
        unlink(NBT_AA_REKEY);
        if(!writeKeyFlag(NBT_AA_LEAVE_FILE)||!writeKeyFlag(NBT_AA_HIDDEN_FILE)||!writeKeyFlag(NBT_AA_TUI_KEY)){
            fprintf(stderr,"[Knob] could not request TerminalUI key handoff\n");
            return;
        }
        g_rekey=(action & TerminalKeys::LEAVE_BACK)?0x02:0x01;
        g_rekeyAt=nowMs();g_rekeyReady=false;
    }
}

void terminalLink(nbt::most::LinkState state, void*) {
    if(state==nbt::most::kUp)return;
    pthread_mutex_lock(&g_backMx);
    g_terminalKeys.reset();
    terminalAction(TerminalKeys::CANCEL);
    g_ccsSrc=g_ccsDst=g_ownDevice=0;g_counterKnown=false;
    pthread_mutex_unlock(&g_backMx);
}

bool sendHmiKey(nbt::most::Client& most, uint8_t bit, bool parking) {
    pthread_mutex_lock(&g_backMx);
    if((parking && (g_rekey||g_terminalKeys.backHeld()||g_terminalKeys.menuHeld())) ||
       !g_ccsSrc||!g_ccsDst||!g_counterKnown || most.state()!=nbt::most::kUp){
        pthread_mutex_unlock(&g_backMx);
        fprintf(stderr,"[Knob] key handoff failed: controller busy or address/counter unknown\n");
        return false;
    }
    const uint16_t src=g_ccsSrc, dst=g_ccsDst;
    const uint8_t c1=nextCounter(g_ccsCounter), c2=nextCounter(c1);
    g_ccsCounter=c2;
    g_ownDevice=(uint16_t)most.deviceId();
    pthread_mutex_unlock(&g_backMx);
    if(parking && (access(NBT_AA_LEAVE_FILE,F_OK)==0 || access(NBT_AA_HIDDEN_FILE,F_OK)!=0))
        return false;
    const bool down=most.send(hardKeyMsg(src,dst,c1,true,bit));
    usleep(100000);
    const bool up=most.send(hardKeyMsg(src,dst,c2,false,bit));
    if(!down||!up)fprintf(stderr,"[Knob] key handoff failed: press=%d release=%d\n",down,up);
    return down&&up;
}

bool parkingInactive() {
    int fd=open(NBT_AA_PDC_STATUS,O_RDONLY);
    if(fd<0)return false;
    char text[160];const ssize_t n=read(fd,text,sizeof(text)-1);
    close(fd);
    if(n<=0)return false;
    text[n]=0;
    const char* d=text;while(*d&&(*d<'0'||*d>'9'))++d;
    return *d && atoi(d)==2;
}

void parkingMenuIfNeeded(nbt::most::Client& most) {
    int fd=open(NBT_AA_PDC_MENU,O_RDONLY);
    if(fd<0)return;
    char text[40];const ssize_t n=read(fd,text,sizeof(text)-1);
    close(fd);
    if(unlink(NBT_AA_PDC_MENU)!=0){perror("[Knob] parking MENU request remove");return;}
    if(n<=0){fprintf(stderr,"[Knob] invalid parking MENU request\n");return;}
    text[n]=0;long long token=0;char extra;
    const long long now=nowMs();
    if(sscanf(text,"%lld %c",&token,&extra)!=1||token>now||now-token>=2500||
       !sessionRunning()||!parkingInactive()||access(NBT_AA_LEAVE_FILE,F_OK)==0){
        fprintf(stderr,"[Knob] parking MENU request expired or cancelled\n");return;
    }
    if(!sendHmiKey(most,0x01,true))return;
    fd=open(NBT_AA_PDC_MENU_ACK_TMP,O_WRONLY|O_CREAT|O_TRUNC,0644);
    if(fd<0){perror("[Knob] parking MENU acknowledgement");return;}
    const int size=snprintf(text,sizeof(text),"%lld\n",token);
    const bool written=write(fd,text,(size_t)size)==size;
    const bool closed=close(fd)==0;
    if(!written||!closed||rename(NBT_AA_PDC_MENU_ACK_TMP,NBT_AA_PDC_MENU_ACK)!=0){
        perror("[Knob] parking MENU acknowledgement");
        unlink(NBT_AA_PDC_MENU_ACK_TMP);
    }
}

void terminalKeysIfNeeded(nbt::most::Client& most) {
    const bool running=sessionRunning();
    const bool visible=access(NBT_AA_HIDDEN_FILE,F_OK)!=0;
    const long long now=nowMs();
    pthread_mutex_lock(&g_backMx);
    if(most.state()!=nbt::most::kUp){
        terminalAction(TerminalKeys::CANCEL);
        pthread_mutex_unlock(&g_backMx);
        return;
    }
    terminalAction(g_terminalKeys.tick(visible,running,now));
    if(!running&&g_rekey)terminalAction(TerminalKeys::CANCEL);
    if(unlink(NBT_AA_REKEY)==0){
        if(g_rekey && now-g_rekeyAt<3000)g_rekeyReady=true;
        else fprintf(stderr,"[Knob] stale TerminalUI key acknowledgement\n");
    }
    if(g_rekey && now-g_rekeyAt>=3000){
        fprintf(stderr,"[Knob] TerminalUI key handoff timed out\n");
        terminalAction(TerminalKeys::CANCEL);
    }
    if(!g_rekeyReady || (g_rekey==0x01 && g_terminalKeys.menuHeld()) ||
       (g_rekey==0x02 && g_terminalKeys.backHeld())){
        pthread_mutex_unlock(&g_backMx);
        return;
    }
    const uint8_t bit=g_rekey;
    g_rekey=0;g_rekeyReady=false;
    pthread_mutex_unlock(&g_backMx);
    sendHmiKey(most,bit,false);
}

void onKnob(const nbt::car::CcsEvent& ev, void*) {
    if(!g_inputEnabled)return;
    char line[48];
    int n;
    const bool idriveKey = !ev.keycode || !strcmp(ev.what, "NAV");
    if (ev.kind == 1 && ev.down && strcmp(ev.what, "PTT")) interruptUserAction();
    const bool back=!strcmp(ev.what,"BACK"), menu=!strcmp(ev.what,"MENU");
    const bool visible=access(NBT_AA_HIDDEN_FILE,F_OK)!=0;
    if(!visible && !ev.cancel && strcmp(ev.what,"PTT") &&
       ((ev.kind==1 && ev.down) || (ev.kind==2 && ev.delta))) {
        writeKeyFlag(NBT_AA_LEAVE_FILE);
        pthread_mutex_lock(&g_backMx);
        if(g_rekey){
            g_terminalKeys.reset();
            terminalAction(TerminalKeys::CANCEL);
        }
        pthread_mutex_unlock(&g_backMx);
    }
    if(ev.kind==1 && (back||menu)){
        const bool running=sessionRunning();
        pthread_mutex_lock(&g_backMx);
        int action=back?g_terminalKeys.back(ev.down,ev.cancel,visible,running,nowMs()):
                        g_terminalKeys.menu(ev.down,ev.cancel,visible,running);
        terminalAction(action);
        pthread_mutex_unlock(&g_backMx);
        if(action & TerminalKeys::SHORT_BACK){
            wheelKeyLine(nbt::AAK_BACK,1,"BACK (short)");
            wheelKeyLine(nbt::AAK_BACK,0,"BACK (short)");
        }
        if(action & TerminalKeys::CONSUME)return;
    }else if(idriveKey && ev.kind==1 && ev.down && !ev.cancel){
        pthread_mutex_lock(&g_backMx);
        if(g_rekey)terminalAction(TerminalKeys::CANCEL);
        pthread_mutex_unlock(&g_backMx);
    }
    // a hard key that stays with iDrive (MENU, OPTION, COM, MEDIA, NAV, MAP: keycode 0) while Android Auto is on
    // screen: tell the HMI page (aa_entry_plugin) that the driver wants iDrive, so it does not pull the page back
    if (idriveKey && ev.kind == 1 && ev.down && !ev.cancel && access(NBT_AA_HIDDEN_FILE, F_OK) != 0) {
        int fd = open(NBT_AA_LEAVE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        // and hide the picture at once: the plugin only reacts to a focus CHANGE of its hold state, which does not come
        // when the state had already lost the focus (car 2026-11-07: MENU without effect after a while)
        fd = open(NBT_AA_HIDDEN_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        printf("[Knob] %s: leave Android Auto (iDrive key)\n", ev.what);
        return;
    }
    // the same key while the picture is hidden (car 2026-11-18): a show request may still be pending in the HMI plugin
    // (its retry after an ignored focus event), which must not pull Android Auto back over the iDrive screen chosen now
    if (idriveKey && ev.kind == 1 && ev.down && !ev.cancel) {
        int fd = open(NBT_AA_LEAVE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
    }
    if (idriveKey) return;
    const bool release = ev.kind == 1 && !ev.down;
    const bool ptt = !strcmp(ev.what, "PTT");
    if (ptt && !sessionRunning()) return;
    if (!release && !ptt && access(NBT_AA_HIDDEN_FILE, F_OK) == 0) {
        printf("[Knob] %s ignored: Android Auto page not on screen\n", ev.what);
        return;
    }
    if (ev.kind == 2) n = snprintf(line, sizeof(line), "R %u %d\n", (unsigned)ev.keycode, ev.delta);
    else n = snprintf(line, sizeof(line), "K %u %d\n", (unsigned)ev.keycode, ev.down ? 1 : 0);
    if (n <= 0 || n >= (int)sizeof(line)) return;
    printf("[Knob->AA] %s %s", ev.what, line);
    forward(line, (size_t)n);
}

// ---- steering wheel: volume and media keys (user report 2026-11-19: "steering-mounted controls for audio and track
// change don't work") ---------------------------------------------------------------------------------------------------
// Volume: Android Auto sound plays on the browser connection, which the car's master volume does not attenuate. The car's
// master level is observed (FBlock 0x20 AudioMaster inst 00, fkt 0xC08 Status, 5 bytes 01 00 LEVEL 00 MAX; car-verified
// in NBT-AAD car/volume_level.hpp: one message ~6 ms after each steering-wheel volume step) and sent to the session as
// "V <percent> 0", which sets the Android Auto media gain. Copies only: the HMI still draws its own volume bar.
// The last level is also kept in volume (RAM) so a new session starts at the right volume.
const char* const kRouteBuilt = "/fs/ram3/nbt-aa-native/audio-route.built";
const char* const kVolumeFile = "/fs/ram3/nbt-aa-native/volume";
int g_volLevel = -1, g_volMax = -1;
uint32_t g_volMs = 0;
void onVolume(const nbt::most::View& m, void*) {
    // main volume only (inst 00): other instances (rear-seat headphones of the 6FH entertainment, call volume, ...) must
    // not change the Android Auto gain. Logged once each so the car log shows them.
    static unsigned otherLogged = 0;
    if (m.inst != 0x00) {
        if (otherLogged < 5 && m.len >= 5) { ++otherLogged; printf("[Volume] 20/%02X level %u/%u ignored (not the main volume)\n", m.inst, m.data[2], m.data[4]); }
        return;
    }
    if (m.len < 5) return;
    const int lv = m.data[2], mx = m.data[4];
    if (mx <= 0 || lv > mx) return;
    if (lv == g_volLevel && mx == g_volMax && m.rxMs - g_volMs < 40) return;   // the same step, repeated within ms
    g_volLevel = lv; g_volMax = mx; g_volMs = m.rxMs;
    const int pct = lv * 100 / mx;
    char line[32];
    int n = snprintf(line, sizeof(line), "V %d 0\n", pct);
    printf("[Volume] car level %d/%d -> Android Auto %d%%\n", lv, mx, pct);
    forward(line, (size_t)n);
    FILE* f = fopen("/fs/ram3/nbt-aa-native/volume.tmp", "w");
    if (f) { fprintf(f, "%d\n", pct); fclose(f); rename("/fs/ram3/nbt-aa-native/volume.tmp", kVolumeFile); }
}

// Track keys: the steering-wheel buttons arrive on FBlock 0x15 (MFL) inst 02 (voice button fkt 0x512 and volume
// fkt 0x401 are known; the skip keys' function ids are not yet known for this car). Every other 0x15 message is logged
// (first 300) so one short drive with the button pressed shows the ids, and mfl.map in the package directory maps them:
//   <fkt hex> <first data byte hex> <Android keycode>     e.g.  "0402 01 87"  (87 NEXT, 88 PREVIOUS, 85 PLAY/PAUSE)
// A mapped media key is sent to the phone as a key tap only while Android Auto is the car's audio source (audio route
// built); otherwise the button stays with iDrive alone (the phone already gets Bluetooth AVRCP in Bluetooth mode).
// Call keys (5 CALL, 6 ENDCALL) and 84 (Assistant) are sent whenever Android Auto runs. They are copies: iDrive still
// gets the button, and its Bluetooth hands-free answers / ends the call itself, so map them only if that does not work.
struct MflKey { unsigned fkt, value, keycode; };
MflKey g_mfl[16];
int g_mflN = 0;
unsigned g_mflLogged = 0;
bool g_defaultRadioMap = false;
void loadMflMap() {
    FILE* f = fopen("/var/opt/hmi/data/rw/NbtAndroidAutoRT/mfl.map", "r");
    if (!f && errno == ENOENT) {
        if (access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/radio-keys", F_OK) != 0) return;
        f = fopen("/var/opt/hmi/data/rw/NbtAndroidAutoRT/mfl-default.map", "r");
        g_defaultRadioMap = f != NULL;
    }
    if (!f) { printf("[MFL] no readable key map: %s\n", strerror(errno)); return; }
    char l[96];
    while (g_mflN < 16 && fgets(l, sizeof(l), f)) {
        unsigned a, b, c;
        if (l[0] == '#' || sscanf(l, "%x %x %u", &a, &b, &c) != 3) continue;
        if (c != 85 && c != 87 && c != 88 && c != 5 && c != 6 && c != 84) {   // 126 / 127 dropped sessions
            printf("[MFL] keycode %u not allowed\n", c);
            continue;
        }
        g_mfl[g_mflN].fkt = a; g_mfl[g_mflN].value = b; g_mfl[g_mflN].keycode = c; ++g_mflN;
        printf("[MFL] fkt %03X value %02X -> Android key %u\n", a, b, c);
    }
    fclose(f);
}
bool radioPress(unsigned value, bool& pressed) {
    if (value == 0) pressed = false;
    if (pressed || (value != 1 && value != 2)) return false;
    return pressed = true;
}

void onMfl(const nbt::most::View& m, void*) {
    if (m.fkt == 0x512 || m.fkt == 0x401) return;          // voice button (ccs_input) and volume (level above)
    if (m.inst == 0x02 && m.op == 0xC && (m.fkt == 0x400 || m.fkt == 0xC30 || m.fkt == 0xC31)) {
        onWheel(m, NULL);
        return;
    }
    if (g_mflLogged < 300) {
        ++g_mflLogged;
        printf("[MFL] 15/%02X fkt=%03X op=%X len=%u:", m.inst, m.fkt, m.op, (unsigned)m.len);
        for (size_t i = 0; i < m.len && i < 12; ++i) printf(" %02x", m.data[i]);
        printf("\n");
    }
    if (m.op != 0xC || !m.len) return;                      // Status only
    static bool radioPressed = false;
    if (g_defaultRadioMap && (m.fkt != 0xC07 || m.inst != 0x0C || !radioPress(m.data[0], radioPressed))) return;
    for (int i = 0; i < g_mflN; ++i) {
        if (g_mfl[i].fkt != m.fkt || g_mfl[i].value != m.data[0]) continue;
        const bool media = g_mfl[i].keycode != 5 && g_mfl[i].keycode != 6 && g_mfl[i].keycode != 84;
        if (g_defaultRadioMap && (!media || !sessionRunning() || mediaState() != 2)) return;
        if (media && access(kRouteBuilt, F_OK) != 0 &&
            !(g_wheelAuxOnly && lastSource() == (int)g_auxSource && sessionRunning())) return;
        static unsigned lastFkt = 0, lastInst = 0, lastValue = 0;
        static long long lastMs = 0;
        const long long t = nowMs();
        if (m.fkt == lastFkt && m.inst == lastInst && m.data[0] == lastValue && t - lastMs < 40) return;
        lastFkt = m.fkt; lastInst = m.inst; lastValue = m.data[0]; lastMs = t;
        if (media) interruptUserAction();
        char line[48];
        int n = snprintf(line, sizeof(line), "K %u 1\nK %u 0\n", g_mfl[i].keycode, g_mfl[i].keycode);
        printf("[MFL->AA] key %u\n", g_mfl[i].keycode);
        forward(line, (size_t)n);
        return;
    }
}

// --trace: observe-only log of EVERY MOST message this client receives (header + first 48 payload bytes), to learn what the
// HMI sends to VideoApp's VideoConnectionMaster / VideoSink when a stock video page opens. Nothing is ever sent.
unsigned g_traced = 0;
int g_filter[8], g_filter_n = 0;          // --filter D7,D8: only these FBlocks (plus everything to/from our device)
unsigned g_mydev = 0;
void onTap(const nbt::most::View& m, nbt::most::MsgClass, void*) {
    char line[360]; int n;
    if (g_filter_n) {
        bool hit = g_mydev && (m.dst == g_mydev || m.src == g_mydev);
        for (int i = 0; i < g_filter_n && !hit; ++i) hit = m.fblock == g_filter[i];
        if (!hit) return;
    }
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    n = snprintf(line, sizeof(line), "%ld.%03ld %04X->%04X %02X/%02X fkt=%03X op=%X tx=%u var=%u/%u tag=%u len=%u:", (long)t.tv_sec,
                 t.tv_nsec / 1000000, m.src, m.dst, m.fblock, m.inst, m.fkt, m.op, m.txType, m.varTag, m.varVal, m.hdrTag,
                 (unsigned)m.len);
    for (size_t i = 0; i < m.len && i < 48 && n < (int)sizeof(line) - 4; ++i) n += snprintf(line + n, sizeof(line) - n, " %02x", m.data[i]);
    printf("%s\n", line);
    ++g_traced;
}

int probe() {
    const char* lib = getenv("NBT_DSI_LIB");
    if (!lib || !*lib) lib = "/opt/sys/lib/libsys_dsi_colibry.so.3";
    void* h = dlopen(lib, RTLD_NOW | RTLD_GLOBAL);
    printf("dlopen(%s) -> %s\n", lib, h ? "OK" : dlerror());
    if (!h) return 3;
    // each line: one symbol, or "a|b" = either the Evo name or the original-NBT name
    static const char* const syms[] = {
        "_ZN14CDSIConnectionC1Ev", "_ZN14CDSIConnection3addER10CDSIClient", "_ZN14CDSIConnection5startEv",
        "_ZN10CDSIClientC1EPKcS1_ii", "_ZN10CDSIClient15setNotificationEj",
        "_ZN11CDSIOStreamC1ER11CDSIChannelP13CDSITCPSocketiN3DSI11RequestTypeENS4_7CommandEjRK8SPartyIDS9_i|"
        "_ZN11CDSIOStreamC1ER11CDSIChannelR13CDSITCPSocketN3DSI11RequestTypeENS4_7CommandEjRK8SPartyIDS9_i",
        "_ZN11CDSIOStream5writeEPKvj|_ZN11CDSIOStream5writeIiEEvRKT_",
        "_ZN11CDSIOStream4sendEi", "_ZN11CDSIOStreamD1Ev", "_ZTV10CDSIClient", 0
    };
    int missing = 0;
    for (int i = 0; syms[i]; ++i) {
        char name[200]; snprintf(name, sizeof(name), "%s", syms[i]);
        char* alt = strchr(name, '|'); if (alt) *alt++ = 0;
        void* p = dlsym(h, name);
        const char* used = name;
        if (!p && alt) { p = dlsym(h, alt); used = alt; }
        printf("  %-100s %s\n", used, p ? "ok" : "MISSING");
        if (!p) ++missing;
    }
    printf(missing ? "NBT_KNOB_PROBE_MISSING %d\n" : "NBT_KNOB_PROBE_OK\n", missing);
    return missing ? 4 : 0;
}
}

int main(int argc, char** argv) {
    long seconds = 0;
    bool trace = false;
    // --send dst,fblock,inst,fkt,op,tx,varTag,varVal,tag[,hexbytes]   (hex, may be given several times; sent in order
    // 300 ms apart once the MOST link is up). src = our own device id.
    std::vector<nbt::most::Msg> sends;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--probe")) return probe();
        if (!strcmp(argv[i], "--trace")) trace = true;
        else if (!strcmp(argv[i], "--filter") && i + 1 < argc) {
            char* s = argv[++i];
            while (*s && g_filter_n < 8) { g_filter[g_filter_n++] = (int)strtoul(s, &s, 16); if (*s == ',') ++s; else break; }
        }
        else if (!strcmp(argv[i], "--send") && i + 1 < argc) {
            unsigned v[9]; char hex[400] = "";
            int k = sscanf(argv[++i], "%x,%x,%x,%x,%x,%x,%x,%x,%x,%399s", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], hex);
            if (k < 9) { fprintf(stderr, "bad --send %s\n", argv[i]); return 2; }
            nbt::most::Msg m;
            m.dst = (uint16_t)v[0]; m.src = 0; m.fblock = (uint8_t)v[1]; m.inst = (uint8_t)v[2]; m.fkt = (uint16_t)v[3];
            m.opType = (uint8_t)v[4]; m.txType = v[5]; m.varTag = v[6]; m.varVal = v[7]; m.hdrTag = v[8];
            for (size_t j = 0; k == 10 && hex[j] && hex[j + 1]; j += 2) { unsigned b; sscanf(hex + j, "%2x", &b); m.data.push_back((uint8_t)b); }
            sends.push_back(m);
        }
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atol(argv[++i]);
        else if (!strcmp(argv[i], "--fifo") && i + 1 < argc) g_fifo = argv[++i];
        else { fprintf(stderr, "usage: %s --probe | [--seconds N] [--fifo /fs/ram3/...]\n", argv[0]); return 2; }
    }
    if (strncmp(g_fifo, "/fs/ram3/", 9) || strstr(g_fifo, "..") || seconds < 0) return 2;
    g_inputEnabled=!trace;
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    signal(SIGPIPE, SIG_IGN);
    // The user's mapping: only BACK of the hard keys goes to the phone (unless overridden in the environment).
    setenv("NBT_KEY_MENU", "0", 0);
    setenv("NBT_KEY_OPTIONS", "0", 0);
    setenv("NBT_KEY_BACK", "4", 0);
    setenv("NBT_KEY_COM", "0", 0);
    setenv("NBT_KEY_MEDIA", "0", 0);
    setenv("NBT_KEY_NAV", "0", 0);
    setenv("NBT_KEY_MAP", "0", 0);

    static nbt::most::Client most;
    static nbt::car::CcsInput ccs;
    ccs.setControllerFilter(&filterController, NULL);
    if (!ccs.attach(most, nbt::car::readCcsConfig(), &onKnob, NULL)) return 3;
    if (!most.addLinkListener(&terminalLink, NULL))
        fprintf(stderr,"[Knob] no room for controller handoff listener\n");
    if (!most.addLinkListener(&interruptLink, NULL))
        fprintf(stderr, "[Interruption] no room for link listener\n");
    if (!trace && !most.addRoute(0x15, 0x02, 0x512, 0xC, &onBmwVoiceButton, NULL))
        fprintf(stderr, "[Interruption] no room for BMW voice button route\n");
    g_wheelUp = wheelKey("NBT_WHEEL_UP", 88); g_wheelDown = wheelKey("NBT_WHEEL_DOWN", 87); g_wheelPush = wheelKey("NBT_WHEEL_PUSH", 85);
    if (!trace && access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/wheel-off", F_OK) != 0) {
        loadMflMap();
        if (!most.addRoute(0x15, nbt::most::kAny, nbt::most::kAny, nbt::most::kAny, &onMfl, NULL))
            printf("[Knob] no room for the steering wheel route\n");
    }
    if (!trace && !most.addRoute(0x20, nbt::most::kAny, 0xC08, nbt::most::kOpStatus, &onVolume, NULL))
        printf("[Knob] no room for the volume route\n");
    g_playAux = wheelKey("NBT_PLAY_AUX", 1) != 0 && !trace;
    {
        const char* v = getenv("NBT_AUX_SOURCE");
        if (v && *v) g_auxSource = (unsigned)strtoul(v, 0, 16) & 0xFF;
        g_auxPause = wheelKey("NBT_AUX_PAUSE", 1) != 0 && !trace;   // a --trace copy never sends keys
        g_auxResume = wheelKey("NBT_AUX_RESUME", 1) != 0;
        g_wheelAuxOnly = wheelKey("NBT_WHEEL_AUX_ONLY", 1) != 0;
    g_listHoldMs = wheelKey("NBT_LIST_HOLD_S", 4) * 1000;
    }
    if (!most.addRoute(0x03, 0x00, 0xC03, 0xC, &onSource, NULL)) printf("[Knob] no room for the audio source route\n");
    if (!most.addRoute(0x03, 0x00, 0x053, nbt::most::kAny, &onSourceResult, NULL)) printf("[Knob] no room for the switch result route\n");
    if (!most.addRoute(0x03, 0x00, 0x054, nbt::most::kAny, &onSourceResult, NULL)) printf("[Knob] no room for the remove result route\n");
    {
        const char* v = getenv("NBT_PROMPT_CONN");             // hex, 0 = no prompts over another source
        g_promptConn = trace ? 0 : (v && *v ? (unsigned)strtoul(v, 0, 16) : 0xB8u);
    }
    unlink(kPromptReady);
    unlink(kSourceFile);
    if (trace && !most.setTap(&onTap, NULL)) return 3;
    if (!most.start("NBTPROJ_KNOB")) return 3;
    printf("nbt_knob: observing the iDrive controller, forwarding to %s%s\n", g_fifo, seconds ? "" : " until SIGTERM");
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    long last_report = 0;
    if (!sends.empty()) {
        for (int w = 0; w < 50 && most.state() != nbt::most::kUp; ++w) usleep(100000);
        g_mydev = most.deviceId();
        printf("nbt_knob: link %s, own device 0x%04X, sending %u message(s)\n", nbt::most::linkStateName(most.state()), g_mydev,
               (unsigned)sends.size());
        for (size_t i = 0; i < sends.size() && !g_stop; ++i) { most.send(sends[i]); usleep(300000); }
    } else {
        for (int w = 0; w < 50 && most.state() != nbt::most::kUp; ++w) usleep(100000);
        g_mydev = most.deviceId();
    }
    bool subscribed = false;
    while (!g_stop) {
        usleep(20000);
        if (most.state() != nbt::most::kUp) subscribed = false;
        else if (!subscribed) subscribed = sourceNotification(most, true);   // answered with the current source
        if (!trace) { terminalKeysIfNeeded(most); parkingMenuIfNeeded(most); }
        if (!trace) favouritesIfNeeded();
        playSwitchIfNeeded(most);
        if (!trace) interruptionIfNeeded();
        if (!trace) promptRouteIfNeeded();
        clock_gettime(CLOCK_MONOTONIC, &t);
        long el = (long)(t.tv_sec - t0.tv_sec);
        if (seconds && el >= seconds) break;
        if (el - last_report >= 30) {
            last_report = el;
            pthread_mutex_lock(&g_mx);
            printf("[Knob] t=%lds link=%s forwarded=%u dropped=%u traced=%u\n", el, nbt::most::linkStateName(most.state()), g_sent,
                   g_dropped, g_traced);
            pthread_mutex_unlock(&g_mx);
        }
    }
    unlink(kPromptReady);
    if (g_promptChild) {
        kill(g_promptChild, SIGTERM);
        while (waitpid(g_promptChild, NULL, 0) < 0 && errno == EINTR) {}
    }
    if (subscribed) { sourceNotification(most, false); usleep(200000); }
    printf("nbt_knob: end forwarded=%u dropped=%u\n", g_sent, g_dropped);
    fflush(stdout);
    _exit(0);   // the DSI library threads are not joined; leave without running their destructors
}
