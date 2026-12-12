/* native_service: the supervisor of Android Auto on the NBT (installed as NbtAndroidAutoRT/native_service).
 *
 * Started by boot.sh in /fs/ram3/nbt-aa-native (RAM). It owns only its own child processes and RAM files; the stock
 * io-nme media service and the HMI are never signalled.
 *
 * What it does, in a loop for as long as it runs:
 *   1. find exactly one phone on USB (find_phone)
 *   2. admit the candidate for the wired owner
 *   3. start the video chain for one session:
 *        fifo_http      serves annexb.fifo (H.264 from the phone) on http://127.0.0.1:18765
 *        decode_runner  plays that URL with the stock Cinemo player into the stock video window
 *        nbt_hwvideo    asks VideoApp (MOST) to show that window in front of iDrive
 *   4. run the Android Auto session                (nbt_android_auto --capture-video <bus> <device>)
 *   5. when the session ends, stop the chain and start over.
 * accessory_window (keeps the stock USB stack away from the phone) runs for the whole service life.
 * nbt_knob and nbt_cluster run only during a connection attempt/session.
 *
 * Behaviour switches are files in the runtime directory (written by boot.sh / the HMI plugin):
 *   center800   phone canvas 800x480 1:1 in the middle of the display
 *   anamorph    phone canvas 800x480 stretched 1.6x horizontally ("wide")  res720    1280x720 canvas, cropped
 *   gate.mode   only touch the phone after the HMI page was opened
 *   bt-audio    Bluetooth sound instead of Android Auto sound
 *   aa-audio    browser audio route instead of the default f6 media source (optional connection id)
 *   prompts-off disable prompts over other car sources in f6 mode
 *   peer.pin    pin the phone's TLS certificate instead of checking the chain
 *
 * Status for the HMI: status.txt (private) and /fs/ram3/nbt-aa-state (world readable), see report().
 * Exit status: 2 = invalid startup conditions; otherwise 0.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "service_lock.h"
#include "video_recovery.h"
#include "aa_video_capture.h"

#ifndef RUNTIME_DIR
#define RUNTIME_DIR "/fs/ram3/nbt-aa-native"
#endif
/* the package folder on flash: switch and config files the user creates live here (native_service itself runs in
 * RUNTIME_DIR, so relative names there would never see them) */
#define PKG_DIR "/var/opt/hmi/data/rw/NbtAndroidAutoRT/"
#ifndef HMI_STATE_FILE
#define HMI_STATE_FILE "/fs/ram3/nbt-aa-state"
#endif
#ifndef HMI_REQUEST_FILE
#define HMI_REQUEST_FILE "/fs/ram3/nbt-aa-request"
#endif
#ifndef CLUSTER_LOG
#define CLUSTER_LOG "/fs/ram3/nbt-cluster.log"
#endif
#ifndef WATCH_SCRIPT
#define WATCH_SCRIPT PKG_DIR "boot.sh"
#endif
#define CINEMO_LIBRARY_PATH "/opt/mm/lib/cinemo:/opt/mm/lib:/lib:/usr/lib"
#define SYSTEM_LIBRARY_PATH "/opt/sys/lib:/lib:/usr/lib"
#define HTTP_LISTENING_FILE "http.listening"
#define HTTP_READY_FILE "http.ready"

static volatile sig_atomic_t stopping;

static void stopped(int signal_number)
{
    stopping = signal_number;
}

static long long ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return -1;
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Default to the f6 main source and mediaout mixer. aa-audio selects the alternative BrowserAudio route;
 * bt-audio overrides both. A failed output or pending browser route falls back on the next session.
 * The knob reads its environment only at startup; its mode is tracked so it can be restarted between sessions. */
static int audio_knob_mode = -1;
static void set_audio_mode(void)
{
    static int saved;
    static char *play, *nav, *pause, *wheel, *media, *prompt, *prompt_conn;
    FILE* f;
    char line[32] = "";
    char* end = 0;
    unsigned long conn = 0xb8;
    int explicit_file = 0;
    const char* why = 0;
    if (!saved) {
#define SAVE_AUDIO_ENV(var, name) do { const char* v = getenv(name); if (v) var = strdup(v); } while (0)
        SAVE_AUDIO_ENV(play, "NBT_PLAY_AUX");
        SAVE_AUDIO_ENV(nav, "NBT_NAV_AUDIO");
        SAVE_AUDIO_ENV(pause, "NBT_AUX_PAUSE");
        SAVE_AUDIO_ENV(wheel, "NBT_WHEEL_AUX_ONLY");
        SAVE_AUDIO_ENV(media, "NBT_AA_MEDIA_OUT");
        SAVE_AUDIO_ENV(prompt, "NBT_AA_PROMPT_OUT");
        SAVE_AUDIO_ENV(prompt_conn, "NBT_PROMPT_CONN");
#undef SAVE_AUDIO_ENV
        saved = 1;
    }
    if (!access("bt-audio", F_OK))
        why = "bt-audio switch";
    else if (!access("audio-output.failed", F_OK))
        why = "audio output failed earlier (audio-output.failed)";
    else if (!access("audio-route.built", F_OK))
        why = "audio route cleanup pending";
    f = why ? 0 : fopen("aa-audio", "r");
    if (f) {
        explicit_file = 1;
        if (fgets(line, sizeof(line), f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t')
                p++;
            if (*p && *p != '\n' && *p != '\r') {
                unsigned long v = strtoul(p, &end, 0);
                /* only 0 (unrouted) or a browser connection 0xb8..0xba: anything else (e.g. 0xf6 left behind by the
                 * closed v0.9.0 package) is refused by audioconn, which marked the route failed and silently moved
                 * every later session to Bluetooth */
                if (end != p && (!*end || *end == '\n' || *end == '\r')) {
                    if (v == 0 || (v >= 0xb8 && v <= 0xba))
                        conn = v;
                    else
                        printf("audio: aa-audio connection 0x%lx ignored (only 0xb8..0xba), using 0xb8\n", v);
                }
            }
        }
        fclose(f);
    }
    if (!why && explicit_file && !access("audio-route.failed", F_OK))
        why = "audio route failed earlier (audio-route.failed)";
    unsetenv("NBT_AA_MEDIA_OUT");
    unsetenv("NBT_AA_PROMPT_OUT");
    unsetenv("NBT_AUDIOCONN");
    unsetenv("NBT_GUIDANCE_BT");
    if (!why && !explicit_file) {
        int prompts = access("prompts-off", F_OK) && access("audio-route.failed", F_OK) &&
                      !access("audioconn", X_OK) && (!prompt_conn || strtoul(prompt_conn, 0, 16));
        printf("audio: Android Auto main source f6\n");
        setenv("NBT_AUDIO_MODE", "bt", 1); /* mediaout, not BrowserAudio */
        setenv("NBT_SDR_DROP", "2,4", 1);
        setenv("NBT_AA_MEDIA_OUT", media && *media ? media : "input_stereo_1", 1);
        setenv("NBT_GUIDANCE_BT", "0", 1);
        if (prompts)
            setenv("NBT_AA_PROMPT_OUT", prompt && *prompt ? prompt : "input_stereo_3", 1);
        else
            printf("audio: prompts over other sources disabled\n");
        setenv("NBT_PROMPT_CONN", prompts ? (prompt_conn ? prompt_conn : "b8") : "0", 1);
        setenv("NBT_AUX_SOURCE", "f6", 1);
        setenv("NBT_PLAY_AUX", play ? play : "1", 1);
        setenv("NBT_NAV_AUDIO", nav ? nav : "1", 1);
        setenv("NBT_AUX_PAUSE", pause ? pause : "1", 1);
        setenv("NBT_WHEEL_AUX_ONLY", wheel ? wheel : "1", 1);
        audio_knob_mode = prompts ? 1 : 3;
        return;
    }
    /* BrowserAudio's output device is A2I input_stereo_3 through liba2i_client (src/android_auto/audio_a2i; the original
     * HU_NBT has no libasound). Car-verified: connection 0xb8 granted and input_stereo_3 audible. */
    if (!why && !explicit_file && access("/opt/sys/lib/liba2i_client.so", F_OK))
        why = "no /opt/sys/lib/liba2i_client.so on this NBT";
    if (!why && conn && access("audioconn", X_OK)) {
        if (explicit_file)
            conn = 0; /* explicit experiment: play unrouted */
        else
            why = "no audioconn program";
    }
    if (why) {
        printf("audio: Bluetooth (%s)\n", why);
        setenv("NBT_AUDIO_MODE", "bt", 1);
        setenv("NBT_SDR_DROP", "2,4,9", 1); /* services not offered to the phone (see NBT-AAD sdr_builder) */
    } else {
        snprintf(line, sizeof(line), "0x%lx", conn);
        printf("audio: Android Auto browser, connection %s\n", line);
        setenv("NBT_AUDIO_MODE", "browser", 1);
        setenv("NBT_SDR_DROP", "2,4", 1);
        setenv("NBT_BROWSER_CONN", line, 1);
        setenv("NBT_AUDIOCONN_RETRIES", "2", 1);
        if (conn)
            setenv("NBT_AUDIOCONN", RUNTIME_DIR "/audioconn", 1);
    }
    setenv("NBT_PROMPT_CONN", "0", 1);
    setenv("NBT_AUX_SOURCE", "bb", 1);
    setenv("NBT_PLAY_AUX", "0", 1);
    setenv("NBT_NAV_AUDIO", "0", 1);
    setenv("NBT_AUX_PAUSE", "0", 1);
    setenv("NBT_WHEEL_AUX_ONLY", "0", 1);
    audio_knob_mode = 0;
}

/* After a session: connection 0xb8 is an interrupting source (radio / Bluetooth paused while it is built). If
 * nbt_android_auto ended without removing it (crash, kill, unplugged mid-song), remove it here. nbt_audioconn keeps
 * audio-route.built before sending a build, until a remove is granted. */
static void audio_route_cleanup_impl(int force)
{
    char cmd[160];
    char line[32], *end;
    unsigned long conn;
    FILE* f;
    static long long last_attempt = -15000;
    int r;
    if (access("audio-route.built", F_OK) || access("audioconn", X_OK) || (!force && ms() - last_attempt < 15000))
        return;
    last_attempt = ms();
    f = fopen("audio-route.built", "r");
    if (!f) { perror("audio-route.built"); return; }
    if (!fgets(line, sizeof(line), f)) {
        fprintf(stderr, "audio: invalid pending route file\n");
        fclose(f);
        return;
    }
    fclose(f);
    conn = strtoul(line, &end, 0);
    if (end == line || (*end != '\n' && *end != '\0') || !conn || conn > 0xffff) {
        fprintf(stderr, "audio: invalid pending route file\n");
        return;
    }
    snprintf(cmd, sizeof(cmd), "./audioconn -r 0x%lx >> audioconn-cleanup.log 2>&1",
             conn);
    r = system(cmd);
    if (r)
        fprintf(stderr, "audio: route cleanup failed (%d), pending until a session or shutdown\n", r);
}

static void audio_route_cleanup(void)
{
    audio_route_cleanup_impl(0);
}

/* ---- persistent event log ------------------------------------------------------------------------------------------
 * /fs/ram3 is lost on every head-unit restart, so after an iDrive reboot nothing showed what happened before it. A few
 * lines per session (start, end, how long, why) plus the tail of the HMI plugin's log are appended to the package
 * directory on flash. Bounded: at 128 KB the file is moved to events.log.1 (one generation kept). Written only on
 * session start/end and every 5 minutes while a session runs, so flash wear stays negligible. */
#ifndef PERSIST_DIR
#define PERSIST_DIR "/var/opt/hmi/data/rw/NbtAndroidAutoRT"
#endif
#define PERSIST_LOG PERSIST_DIR "/events.log"

static void plog_rotate(void)
{
    struct stat st;
    if (!stat(PERSIST_LOG, &st) && st.st_size > 128 * 1024)
        rename(PERSIST_LOG, PERSIST_LOG ".1");
}

static void plog_line(const char* fmt, const char* a, unsigned session)
{
    FILE* f;
    time_t now = time(0);
    char when[32];
    if (access(PERSIST_DIR "/incident-logging", F_OK) &&
        access(PERSIST_DIR "/extended-log-history", F_OK)) return;
    plog_rotate();
    f = fopen(PERSIST_LOG, "a");
    if (!f)
        return;
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&now));
    fprintf(f, "%s up=%llds session=%u ", when, ms() / 1000, session);
    fprintf(f, fmt, a ? a : "");
    fputc('\n', f);
    fclose(f);
}

/* the last 3 KB of a RAM log, framed, into the persistent log */
static void plog_tail(const char* path, const char* label)
{
    FILE *in, *out;
    char buf[3072];
    size_t n;
    long size;
    if (access(PERSIST_DIR "/incident-logging", F_OK)) return;
    in = fopen(path, "r");
    if (!in)
        return;
    fseek(in, 0, SEEK_END);
    size = ftell(in);
    fseek(in, size > (long)sizeof(buf) ? size - (long)sizeof(buf) : 0, SEEK_SET);
    n = fread(buf, 1, sizeof(buf), in);
    fclose(in);
    plog_rotate();
    out = fopen(PERSIST_LOG, "a");
    if (!out)
        return;
    fprintf(out, "---- tail of %s ----\n", label);
    fwrite(buf, 1, n, out);
    if (n && buf[n - 1] != '\n')
        fputc('\n', out);
    fprintf(out, "---- end ----\n");
    fclose(out);
}

/* ---- incidents ----------------------------------------------------------------------------------------------------
 * Something went wrong: incident.sh (package folder) saves a snapshot (state, RAM log tails, our processes, the QNX
 * system log) to incidents/ and an INCIDENT line to events.log, so the logs can be pulled later from the Mac
 * (scripts/nbt_pull_logs.py) without anybody being connected when it happened. Detached (double fork: never blocks the
 * service, no zombie). The same kind is recorded at most once per min_gap_ms. */
static unsigned g_incident_session;

static void incident(const char* kind, const char* detail, long long min_gap_ms)
{
    static char kinds[8][24];
    static long long last[8];
    static unsigned nkinds;
    unsigned i;
    long long now = ms();
    pid_t p;
    if (access(PERSIST_DIR "/incident-logging", F_OK)) return;
    for (i = 0; i < nkinds; ++i)
        if (!strcmp(kinds[i], kind))
            break;
    if (i < nkinds && now - last[i] < min_gap_ms)
        return;
    if (i == nkinds && nkinds < 8)
        snprintf(kinds[nkinds++], sizeof(kinds[0]), "%s", kind);
    if (i < 8)
        last[i] = now;
    p = fork();
    if (p == 0) {
        if (fork() == 0) {
            char session[16];
            snprintf(session, sizeof(session), "%u", g_incident_session);
            setpgid(0, 0);
            execl("/bin/sh", "sh", PERSIST_DIR "/incident.sh", kind, session, detail ? detail : "", (char*)0);
            _exit(127);
        }
        _exit(0);
    }
    if (p > 0)
        while (waitpid(p, 0, 0) < 0 && errno == EINTR) {
        }
}

static void summary_error(const char* message)
{
    int saved_errno = errno;
    struct stat st;
    FILE* f = fopen("session-summary-errors.log",
                    !stat("session-summary-errors.log", &st) && st.st_size > 32768 ? "w" : "a");
    if (f) {
        fprintf(f, "%s: errno=%d\n", message, saved_errno);
        fclose(f);
    } else
        perror(message);
}

enum { SUMMARY_CAPTURE_NOT_STARTED, SUMMARY_CAPTURE_CANDIDATE, SUMMARY_CAPTURE_UNAVAILABLE };

/* Copy a bounded tail before detaching: the next service can reuse capture-N.log. */
static void session_summary(unsigned session, const char* detail, int capture_state)
{
    char name[] = "session-summary-XXXXXX", path[256], capture_name[48], line[1024], evidence[3000] = "";
    size_t used = 0;
    int fd, truncated = 0, read_error = 0, capture_available = 0;
    long length = 0;
    FILE *capture = NULL, *out;
    pid_t p;
    time_t now;
    char when[32];
    if (access(PERSIST_DIR "/incident-logging", F_OK))
        return;
    if (capture_state == SUMMARY_CAPTURE_CANDIDATE) {
        snprintf(capture_name, sizeof(capture_name), "capture-%u.log", session);
        capture = fopen(capture_name, "r");
        if (capture) {
            capture_available = 1;
            if (fseek(capture, 0, SEEK_END) || (length = ftell(capture)) < 0 ||
                fseek(capture, length > 32768 ? length - 32768 : 0, SEEK_SET)) {
                read_error = 1;
            } else {
                if (length > 32768)
                    (void)fgets(line, sizeof(line), capture);
                while (fgets(line, sizeof(line), capture)) {
                    if (!strncmp(line, "AA_USB_IN_", 10) || !strncmp(line, "AA_USB_OUT_", 11) ||
                        !strncmp(line, "AA_USB_TRANSPORT_SUMMARY ", 25) ||
                        !strncmp(line, "AA_USB_CAPTURE_STOP ", 20) ||
                        !strncmp(line, "AA_VIDEO_CAPTURE_STOP ", 22) ||
                        !strncmp(line, "AA_VIDEO_CAPTURE_END ", 21)) {
                        size_t n = strlen(line);
                        if (n >= sizeof(evidence) - used) {
                            truncated = 1;
                            break;
                        }
                        memcpy(evidence + used, line, n + 1);
                        used += n;
                    }
                }
                if (ferror(capture))
                    read_error = 1;
            }
            fclose(capture);
        }
    }
    fd = mkstemp(name);
    if (fd < 0) {
        summary_error("cannot create session summary");
        return;
    }
    out = fdopen(fd, "w");
    if (!out) {
        summary_error("cannot open session summary");
        close(fd);
        unlink(name);
        return;
    }
    now = time(NULL);
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&now));
    fprintf(out, "session=%ld-%u time=%s uptime_ms=%lld\noutcome=%s\n",
            (long)getpid(), session, when, ms(), detail);
    fprintf(out, "capture=%s tail_bytes=%ld read_error=%d evidence_truncated=%d\n",
            capture_state == SUMMARY_CAPTURE_NOT_STARTED ? "not_started" : !capture_available ? "unavailable" : "tail_only",
            length > 32768 ? 32768L : length, read_error, truncated);
    fputs(evidence, out);
    if (fclose(out)) {
        summary_error("cannot write session summary");
        unlink(name);
        return;
    }
    snprintf(path, sizeof(path), RUNTIME_DIR "/%s", name);
    p = fork();
    if (p == 0) {
        pid_t worker = fork();
        if (worker == 0) {
            struct stat st;
            int flags = O_WRONLY | O_CREAT | O_APPEND;
            int errors;
            if (!stat("session-summary-errors.log", &st) && st.st_size > 32768)
                flags |= O_TRUNC;
            errors = open("session-summary-errors.log", flags, 0600);
            if (errors >= 0) {
                dup2(errors, 2);
                if (errors > 2)
                    close(errors);
            }
            setpgid(0, 0);
            execl("/bin/sh", "sh", PERSIST_DIR "/incident.sh", "session-summary", path, (char*)0);
            perror("cannot execute session summary worker");
            unlink(name);
            _exit(127);
        }
        if (worker < 0) {
            summary_error("cannot detach session summary worker");
            unlink(name);
        }
        _exit(0);
    }
    if (p < 0) {
        summary_error("cannot start session summary worker");
        unlink(name);
    } else {
        while (waitpid(p, 0, 0) < 0 && errno == EINTR) {
        }
    }
}

/* ---- child processes ------------------------------------------------------------------------------------------- */

typedef struct {
    pid_t pid; /* 0 = not running */
    int status;
    const char* name; /* args[0], for incident reports */
    pid_t started_pid;
} Child;

/* 1 while the child runs; reaps it (pid = 0) once it has ended */
static int alive(Child* c)
{
    int s;
    pid_t r;
    if (!c->pid)
        return 0;
    do {
        r = waitpid(c->pid, &s, WNOHANG);
    } while (r < 0 && errno == EINTR);
    if (r < 0) {
        char d[112];
        snprintf(d, sizeof(d), "%s pid=%ld errno=%d", c->name, (long)c->pid, errno);
        plog_line("waitpid failed: %s", d, g_incident_session);
        c->status = -1;
        c->pid = 0;
        return 0;
    }
    if (r == c->pid) {
        c->pid = 0;
        c->status = s;
        /* died by a signal we did not send (end() uses SIGTERM, then SIGKILL): a crash (SIGSEGV, SIGABRT, ...) */
        if (WIFSIGNALED(s) && WTERMSIG(s) != SIGTERM && WTERMSIG(s) != SIGKILL) {
            char d[96];
            snprintf(d, sizeof(d), "%s died by signal %d", c->name ? c->name : "?", WTERMSIG(s));
            plog_line("CRASH %s", d, g_incident_session);
            incident("crash", d, 10000);
        }
        return 0;
    }
    return r == 0;
}

/* Stop a child and its whole process group, then SIGKILL after the caller's bounded grace. */
static void end_after(Child* c, long long grace_ms)
{
    long long until;
    if (!alive(c))
        return;
    kill(-c->pid, SIGTERM);
    until = ms() + grace_ms;
    while (alive(c) && ms() < until)
        usleep(20000);
    if (alive(c)) {
        char d[96];
        snprintf(d, sizeof(d), "%s pid=%ld did not stop after SIGTERM; sending SIGKILL", c->name, (long)c->pid);
        plog_line("child shutdown: %s", d, g_incident_session);
        kill(-c->pid, SIGKILL);
        while (waitpid(c->pid, &c->status, 0) < 0 && errno == EINTR) {
        }
        c->pid = 0;
    }
}

static void end(Child* c)
{
    end_after(c, 5000);
}

/* start args[0] in its own process group, stdin from input (or /dev/null), stdout+stderr to log (or /dev/null) */
static Child spawn(char* const args[], const char* input, const char* log)
{
    Child c = {0, -1, 0, 0};
    c.name = args[0];
    c.pid = fork();
    if (!c.pid) {
        int fd;
        if (setpgid(0, 0))
            _exit(125);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        fd = open(input ? input : "/dev/null", O_RDONLY);
        if (fd < 0)
            _exit(126);
        dup2(fd, 0);
        if (fd > 2)
            close(fd);
        fd = open(log ? log : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0)
            _exit(126);
        dup2(fd, 1);
        dup2(fd, 2);
        if (fd > 2)
            close(fd);
#ifdef NBT_BUILD_ID
        if (log && sizeof(NBT_BUILD_ID) > 1) {
            static const char header[] = "NBT_SUPERVISOR_BUILD " NBT_BUILD_ID "\n";
            if (write(1, header, sizeof(header) - 1) != (ssize_t)(sizeof(header) - 1))
                perror("native_service: cannot write log build header");
        }
#endif
        execv(args[0], args);
        _exit(127);
    }
    if (c.pid < 0)
        c.pid = 0;
    else {
        c.started_pid = c.pid;
        setpgid(c.pid, c.pid);
    }
    return c;
}

static void start_session_helpers(Child* knob, Child* cluster, int cluster_enabled)
{
    setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
    if (!stopping && !access("nbt_knob", X_OK)) {
        if (!mkfifo("input.fifo", 0600) || errno == EEXIST) {
            char* args[] = {"./nbt_knob", 0};
            *knob = spawn(args, 0, "knob.log");
            if (!knob->pid)
                perror("native_service: cannot start nbt_knob");
        } else {
            perror("native_service: cannot create input.fifo");
        }
    }
    if (!stopping && cluster_enabled && !access("nbt_cluster", X_OK)) {
        char* args[] = {"./nbt_cluster", 0};
        *cluster = spawn(args, 0, CLUSTER_LOG);
        if (!cluster->pid)
            perror("native_service: cannot start nbt_cluster");
    }
    setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
}

static void stop_session_helpers(Child* knob, Child* cluster)
{
    end(cluster);
    end(knob);
    unlink("input.fifo");
}

/* ---- status for the HMI page ------------------------------------------------------------------------------------ */

/* The private status.txt plus a world-readable copy /fs/ram3/nbt-aa-state ("state=..", "phone=0|1") for the HMI plugin
 * (aa_entry_plugin). Rewritten at least every 2 s while the service runs, so a stale file means "service down".
 * States: waiting_for_phone, several_devices, waiting_for_hmi, connecting, unsupported_device, replug_required,
 *         starting_decoder, running, draining, stopped. */
static int g_phone_present;
static long long g_last_report;
static char g_last_state[32];
static unsigned g_wired_stage;
enum { CAPTURE_SETUP_CHANGED = 16 };
static Child g_log_watcher = {0, -1, 0, 0};

static int watch_session(const char* state)
{
    return !strcmp(state, "connecting") || !strcmp(state, "starting_decoder") ||
           !strcmp(state, "running") || !strcmp(state, "draining");
}

static void update_log_watcher(const char* state)
{
    const int active = watch_session(state);
    const int was_active = watch_session(g_last_state);
    if (!active && was_active) {
        end(&g_log_watcher);
    } else if (active && !was_active && !stopping) {
        char owner[24];
        char* args[] = {"/bin/sh", WATCH_SCRIPT, "--watch", owner, 0};
        if (access(WATCH_SCRIPT, R_OK)) {
            perror("native_service: cannot read diagnostic watcher");
            return;
        }
        snprintf(owner, sizeof(owner), "%ld", (long)getpid());
        setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
        g_log_watcher = spawn(args, 0, "log-watch.log");
        setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
        if (!g_log_watcher.pid)
            perror("native_service: cannot start diagnostic watcher");
    } else if (active && strcmp(state, g_last_state) && g_log_watcher.pid && !alive(&g_log_watcher)) {
        fprintf(stderr, "native_service: diagnostic watcher ended unexpectedly\n");
    }
}

static void report(const char* state, unsigned session)
{
    static const char* const stages[] = {"usb", "version", "tls", "discovery"};
    const char* setup = !strcmp(state, "connecting") ? stages[g_wired_stage] :
                        !strcmp(state, "running") ? "video_unconfirmed" : "none";
    if (!strcmp(setup, "none"))
        g_wired_stage = 0;
    FILE* f = fopen("status.tmp", "w");
    if (f) {
        fprintf(f, "pid=%d\nstate=%s\nsession=%u\nphone=%d\nsetup=%s\n",
                (int)getpid(), state, session, g_phone_present, setup);
        fclose(f);
        rename("status.tmp", "status.txt");
    }
    f = fopen(HMI_STATE_FILE ".tmp", "w");
    if (f) {
        fprintf(f, "state=%s\nphone=%d\nsession=%u\nsetup=%s\n", state, g_phone_present, session, setup);
        fclose(f);
        chmod(HMI_STATE_FILE ".tmp", 0644);
        rename(HMI_STATE_FILE ".tmp", HMI_STATE_FILE);
    }
    update_log_watcher(state);
    if (state != g_last_state)
        snprintf(g_last_state, sizeof(g_last_state), "%s", state);
    g_last_report = ms();
}

static void keep_reported(unsigned session)
{
    if (ms() - g_last_report >= 2000)
        report(g_last_state, session);
}

static int read_capture_events(int fd, int* ready, char* terminal)
{
    char event;
    int result = 0;
    for (;;) {
        ssize_t n = read(fd, &event, 1);
        if (n == 1) {
            if (event == NBT_CAPTURE_READY && !*ready && !*terminal) {
                *ready = 1;
                g_wired_stage = 0;
                result = (result & ~4) | 1;
            } else if (event == NBT_CAPTURE_RECOVERING && !*terminal) {
                *ready = 0;
                g_wired_stage = 0;
                result = (result & ~1) | 4;
            } else if (event == NBT_CAPTURE_PREPARE && !*ready && !*terminal && !(result & 8)) {
                result |= 8;
            } else if (event && !*terminal && strchr("UCDGTOPVLFKBI", event)) {
                *terminal = event;
                g_wired_stage = 0;
            } else if (event == NBT_CAPTURE_STEP_VERSION || event == NBT_CAPTURE_STEP_TLS ||
                       event == NBT_CAPTURE_STEP_DISCOVERY) {
                const unsigned stage = event == NBT_CAPTURE_STEP_VERSION ? 1 : event == NBT_CAPTURE_STEP_TLS ? 2 : 3;
                if (!*terminal && !*ready && stage > g_wired_stage) {
                    g_wired_stage = stage;
                    result |= CAPTURE_SETUP_CHANGED;
                }
            } else {
                return -1;
            }
        } else if (!n) {
            return result | 2;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return result;
        } else {
            return -1;
        }
    }
}

static int capture_setup_expired(long long start, long long now, int ready)
{
    return !ready && (start < 0 || now < start || now - start >= 60000);
}

/* ---- phone detection --------------------------------------------------------------------------------------------- */

/* Generic phone detection (any Android phone, no list): every USB device except
 *   - the head unit's own devices: PEIKER telematics 2239:f004 (vendor 0x2239) is always on bus 0 address 1
 *   - Apple (0x05ac, no Android Auto), hubs (class 0x09), communication/HID/audio/mass-storage/video device classes
 *   - devices that already answered the AOA probe with "not supported" (ignored until they are unplugged)
 * is a candidate. Accessory mode is 18d1:2d00, or 18d1:2d01 with USB debugging on. Exactly one candidate is required. */
#define USB_VENDOR_PEIKER 0x2239
#define USB_VENDOR_APPLE 0x05ac
#define USB_VENDOR_GOOGLE 0x18d1
#define AOA_PRODUCT_ACCESSORY 0x2d00
#define AOA_PRODUCT_ACCESSORY_ADB 0x2d01
#define PHONE_NONE 0
#define PHONE_NORMAL 1    /* a candidate phone in its normal USB mode: has to be switched to accessory mode */
#define PHONE_ACCESSORY 2 /* already in Android Open Accessory mode: ready for the session */
#define PHONE_INVENTORY_ERROR (-1)

typedef struct {
    int bus, addr;
    unsigned v, p; /* USB vendor and product id */
} UsbDev;

static UsbDev g_ignored[8];
static int g_ignored_n;

static int ignored(const UsbDev* u)
{
    int i;
    for (i = 0; i < g_ignored_n; ++i)
        if (g_ignored[i].bus == u->bus && g_ignored[i].addr == u->addr && g_ignored[i].v == u->v &&
            g_ignored[i].p == u->p)
            return 1;
    return 0;
}

static void ignore_dev(int bus, int addr, unsigned v, unsigned p)
{
    if (g_ignored_n < 8) {
        UsbDev u = {bus, addr, v, p};
        g_ignored[g_ignored_n++] = u;
    }
}

static unsigned found_v, found_p; /* vendor/product of the last normal-mode candidate (for NBT_PHONE_ID) */
static unsigned found_aoa;        /* product id of the last accessory-mode device (0x2d00 or 0x2d01) */

static int usb_retry_blocked(int* failed, int type, int phone_present)
{
    if (!*failed)
        return 0;
    if (type == PHONE_NONE && !phone_present) {
        *failed = 0;
        return 0;
    }
    return 1;
}

static int usb_session_failed(int capture_ended, char terminal)
{
    return !capture_ended || (terminal != NBT_CAPTURE_END_CANCELLED && terminal != NBT_CAPTURE_END_REMOVED &&
                              terminal != NBT_CAPTURE_END_USB_STALE && terminal != NBT_CAPTURE_END_CLOCK &&
                              terminal != NBT_CAPTURE_END_PEER_EXIT && terminal != NBT_CAPTURE_END_UNSUPPORTED);
}

enum fresh_usb_state { FRESH_USB_RESUME, FRESH_USB_WAIT, FRESH_USB_EXPIRED };

static enum fresh_usb_state fresh_usb_status(int type, int phone_present, int bus, const UsbDev* previous,
                                             long long now, long long deadline)
{
    if (now < 0 || now >= deadline)
        return FRESH_USB_EXPIRED;
    /* The stale handle was in accessory mode. A unique normal-mode phone, or
     * an empty inventory before the next attach, demonstrates a transition. */
    if (type == PHONE_NONE && !phone_present)
        return FRESH_USB_RESUME;
    if (type == PHONE_NORMAL && bus == previous->bus &&
        (!previous->v || (found_v == previous->v && found_p == previous->p)))
        return FRESH_USB_RESUME;
    return FRESH_USB_WAIT;
}

static int wait_for_clock(int type, int phone_present, time_t now)
{
    return (type != PHONE_NONE || phone_present) && now >= 0 && now < 1577836800 /* 2020-01-01 UTC */;
}

static int read_usb_inventory(char* output, size_t capacity)
{
    int p[2], status = 0, ok = 0, eof = 0;
    size_t used = 0;
    pid_t child, waited;
    long long deadline;
    if (pipe(p)) return 0;
    child = fork();
    if (child == 0) {
        close(p[0]);
        if (dup2(p[1], STDOUT_FILENO) < 0 ||
            setenv("LD_LIBRARY_PATH", "/lib:/usr/lib:/opt/sys/lib", 1))
            _exit(126);
        if (p[1] != STDOUT_FILENO) close(p[1]);
        execlp("usb", "usb", (char*)0);
        _exit(127);
    }
    close(p[1]);
    if (child < 0) {
        close(p[0]);
        return 0;
    }
    deadline = ms();
    if (deadline >= 0) deadline += 3000;
    while (!stopping && !eof && p[0] < FD_SETSIZE) {
        long long now = ms();
        long long remaining = deadline - now;
        fd_set readfds;
        struct timeval timeout;
        int rc;
        ssize_t n;
        if (deadline < 0 || now < 0 || remaining <= 0 || used == capacity - 1) break;
        if (remaining > 200) remaining = 200;
        FD_ZERO(&readfds);
        FD_SET(p[0], &readfds);
        timeout.tv_sec = (long)(remaining / 1000);
        timeout.tv_usec = (long)(remaining % 1000) * 1000;
        rc = select(p[0] + 1, &readfds, 0, 0, &timeout);
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0) break;
        if (!rc) continue;
        n = read(p[0], output + used, capacity - 1 - used);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) break;
        if (!n) eof = 1;
        else used += (size_t)n;
    }
    close(p[0]);
    while (eof && !stopping) {
        long long now = ms();
        if (deadline < 0 || now < 0 || now >= deadline) break;
        waited = waitpid(child, &status, WNOHANG);
        if (waited == child) {
            ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            child = 0;
            break;
        }
        if (waited < 0 && errno != EINTR) {
            if (errno == ECHILD) child = 0;
            break;
        }
        usleep(20000);
    }
    if (child > 0) {
        kill(child, SIGKILL);
        do {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
    }
    if (memchr(output, 0, used)) ok = 0;
    output[used] = 0;
    if (!ok) fprintf(stderr, "native_service: USB inventory failed or exceeded its bounds\n");
    return ok;
}

/* Parses the output of the QNX "usb" tool. Returns PHONE_NORMAL / PHONE_ACCESSORY with *bus / *device set when exactly
 * one candidate is present, else PHONE_NONE. Also updates g_phone_present (any candidate seen). */
static int find_phone(int* bus, int* device)
{
    char* output = (char*)malloc(65536);
    char *line, *next;
    int b = -1, result = 0, matches = 0, n = 0, cur = -1, overflow = 0, saw_bus = 0, invalid = 0, i, j;
    UsbDev dev[64];
    unsigned cls[64];
    int have_cls[64];
    if (!output) {
        perror("native_service: cannot allocate USB inventory");
        return PHONE_INVENTORY_ERROR;
    }
    if (!read_usb_inventory(output, 65536)) {
        free(output);
        return PHONE_INVENTORY_ERROR;
    }
    for (line = output; *line; line = next) {
        int d;
        unsigned x;
        size_t length;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        else next = line + strlen(line);
        length = strlen(line);
        if (length >= 255) overflow = 1;
        if (sscanf(line, "USB %d", &b) == 1 && b >= 0) {
            saw_bus = 1;
            cur = -1;
            continue;
        }
        if (sscanf(line, "Device Address : %d", &d) == 1) {
            cur = -1;
            if (b >= 0 && d > 0) {
                if (n < (int)(sizeof(dev) / sizeof(dev[0]))) {
                    cur = n++;
                    dev[cur].bus = b;
                    dev[cur].addr = d;
                    dev[cur].v = dev[cur].p = 0;
                    cls[cur] = 0;
                    have_cls[cur] = 0;
                } else {
                    overflow = 1;
                }
            } else
                invalid = 1;
            continue;
        }
        if (cur < 0)
            continue;
        if (sscanf(line, "Vendor : 0x%x", &x) == 1)
            dev[cur].v = x;
        else if (sscanf(line, "Product : 0x%x", &x) == 1)
            dev[cur].p = x;
        else if (!have_cls[cur] && sscanf(line, "Class : 0x%x", &x) == 1) {
            cls[cur] = x; /* the first Class line is the device class */
            have_cls[cur] = 1;
        }
    }
    free(output);
    for (i = 0; i < n; ++i)
        if (!dev[i].v || !dev[i].p || !have_cls[i]) invalid = 1;
    if (overflow || !saw_bus || invalid) {
        fprintf(stderr, "native_service: invalid USB inventory overflow=%d saw_bus=%d malformed=%d\n",
                overflow, saw_bus, invalid);
        return PHONE_INVENTORY_ERROR;
    }

    /* forget ignored devices that are gone */
    for (i = 0; i < g_ignored_n;) {
        int seen = 0;
        for (j = 0; j < n; ++j)
            if (dev[j].bus == g_ignored[i].bus && dev[j].addr == g_ignored[i].addr && dev[j].v == g_ignored[i].v &&
                dev[j].p == g_ignored[i].p)
                seen = 1;
        if (seen)
            ++i;
        else
            g_ignored[i] = g_ignored[--g_ignored_n];
    }

    g_phone_present = 0;
    for (i = 0; i < n; ++i) {
        UsbDev* u = &dev[i];
        int type = PHONE_NONE;
        unsigned c = cls[i];
        if (!u->v || !u->p || u->v == USB_VENDOR_PEIKER || u->v == USB_VENDOR_APPLE)
            continue;
        /* audio, communication, HID, mass storage, hub, video */
        if (c == 0x01 || c == 0x02 || c == 0x03 || c == 0x08 || c == 0x09 || c == 0x0e)
            continue;
        if (u->v == USB_VENDOR_GOOGLE && (u->p == AOA_PRODUCT_ACCESSORY || u->p == AOA_PRODUCT_ACCESSORY_ADB))
            type = PHONE_ACCESSORY;
        else if (!ignored(u))
            type = PHONE_NORMAL;
        if (!type)
            continue;
        g_phone_present = 1;
        ++matches;
        *bus = u->bus;
        *device = u->addr;
        result = type;
        if (type == PHONE_NORMAL) {
            found_v = u->v;
            found_p = u->p;
        } else
            found_aoa = u->p;
    }
    return matches == 1 ? result : 0;
}

/* ---- small helpers ------------------------------------------------------------------------------------------------ */

/* read and discard everything currently in a non-blocking descriptor */
static void drain(int fd)
{
    char b[65536];
    while (read(fd, b, sizeof(b)) > 0) {
    }
}

/* center800: nbt_hwvideo hides the iDrive HMI window while Android Auto is in front; make sure it is visible again after
 * nbt_hwvideo ended (also after a crash or SIGKILL of it) */
static void hmi_visible(void)
{
    int r = system("LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib ./nbt_hwvideo --hmi-visible >/dev/null 2>&1");
    (void)r;
}

/* nbt_hwvideo for one session; restart > 0: a later attempt in the same session (own log file). */
static Child start_hwvideo(int center, unsigned session, unsigned restart)
{
    char* args[] = {"./nbt_hwvideo", "--rows", "480", center ? "--viewport" : 0,
                    "240,0,800,480", 0};
    char hwname[48];
    Child c;
    if (restart)
        snprintf(hwname, sizeof(hwname), "hwvideo-%u.%u.log", session, restart);
    else
        snprintf(hwname, sizeof(hwname), "hwvideo-%u.log", session);
    setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
    c = spawn(args, 0, hwname);
    setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
    return c;
}

static int wait_video_marker(const char* path, Child* http, Child* decoder, Child* capture,
                             unsigned session, long long limit)
{
    while (!stopping && alive(http) && (!decoder || alive(decoder)) && (!capture || alive(capture))) {
        long long now = ms();
        if (now < 0 || now >= limit)
            break;
        if (!access(path, F_OK))
            return 1;
        if (errno != ENOENT) {
            perror(path);
            return 0;
        }
        keep_reported(session);
        usleep(100000);
    }
    if (!stopping)
        fprintf(stderr, "native_service: video startup failed waiting for %s\n", path);
    return 0;
}

static int start_video_chain(Child* http, Child* decoder, Child* hwv, Child* capture,
                             int center, int ana, int res720,
                             unsigned session, unsigned generation)
{
    char *http_args[] = {"./fifo_http", "annexb.fifo", HTTP_READY_FILE, HTTP_LISTENING_FILE, 0};
    char *decoder_args[] = {"./decode_runner", "0", RUNTIME_DIR "/NmeCmdLine",
                            "http://127.0.0.1:18765/live.h264",
                            (center || ana) ? "screencenter" : res720 ? "screen720" : "screen", 0};
    char name[64];
    long long limit;
    if (stopping)
        return 0;
    if ((unlink(HTTP_READY_FILE) && errno != ENOENT) ||
        (unlink(HTTP_LISTENING_FILE) && errno != ENOENT)) {
        perror("native_service: clear video startup markers");
        return 0;
    }
    limit = ms();
    if (limit < 0) {
        perror("native_service: video startup clock");
        return 0;
    }
    limit += 10000;
    snprintf(name, sizeof(name), "fifo-http-%u.%u.log", session, generation);
    *http = spawn(http_args, 0, name);
    if (!wait_video_marker(HTTP_LISTENING_FILE, http, NULL, capture, session, limit) || stopping)
        return 0;
    snprintf(name, sizeof(name), "decoder-%u.%u.log", session, generation);
    *decoder = spawn(decoder_args, 0, name);
    if (!wait_video_marker(HTTP_READY_FILE, http, decoder, capture, session, limit) || stopping)
        return 0;
    if (!generation || access("/fs/ram3/nbt-aa-hidden", F_OK))
        *hwv = start_hwvideo(center, session, generation);
    return 1;
}

static int video_recovery_failed(const char* token, unsigned generation, const char* stage, int error)
{
    printf("AA_VIDEO_RECOVERY session=%s generation=%u state=failed stage=%s errno=%d uptime_ms=%lld\n",
           token, generation, stage, error, ms());
    return 0;
}

static int recover_video_chain(Child* http, Child* decoder, Child* hwv, Child* capture,
                               int center, int ana, int res720,
                               unsigned session, unsigned generation, const char* token)
{
    long long limit = ms() + 5000;
    unsigned seen;
    char state[32];
    int fifo, opened = 0;
    printf("AA_VIDEO_RECOVERY session=%s generation=%u state=requested uptime_ms=%lld\n", token, generation, ms());
    if (!video_recovery_publish(NBT_VIDEO_CONTROL, token, generation, "pause"))
        return video_recovery_failed(token, generation, "request_pause", errno);
    while (!stopping && alive(capture) && ms() < limit) {
        if (video_recovery_read(NBT_VIDEO_STATUS, token, &seen, state, sizeof(state)) &&
            seen == generation && !strcmp(state, "paused"))
            break;
        keep_reported(session);
        usleep(100000);
    }
    if (stopping || !alive(capture) || ms() >= limit)
        return video_recovery_failed(token, generation, "await_pause", 0);
    end(hwv);
    end(http);
    end(decoder);
    if (center)
        hmi_visible();
    fifo = open("annexb.fifo", O_RDONLY | O_NONBLOCK);
    if (fifo < 0)
        return video_recovery_failed(token, generation, "drain_fifo", errno);
    drain(fifo);
    close(fifo);
    if (!alive(capture) || stopping ||
        !start_video_chain(http, decoder, hwv, capture, center, ana, res720,
                           session, generation))
        return video_recovery_failed(token, generation, "start_children", 0);
    if (!video_recovery_publish(NBT_VIDEO_CONTROL, token, generation, "ready"))
        return video_recovery_failed(token, generation, "publish_ready", errno);
    limit = ms() + 10000;
    while (!stopping && alive(capture) && alive(http) && alive(decoder)) {
        if (video_recovery_read(NBT_VIDEO_STATUS, token, &seen, state, sizeof(state)) && seen == generation) {
            if (!strcmp(state, "running"))
                return 1;
            if (!strcmp(state, "failed") || !strcmp(state, "fault"))
                break;
            if (!strcmp(state, "opened") && !opened) {
                opened = 1;
                limit = ms() + 10000;
            }
        }
        if (opened && !access("/fs/ram3/nbt-aa-hidden", F_OK))
            limit = ms() + 10000;
        else if (ms() >= limit)
            break;
        keep_reported(session);
        usleep(100000);
    }
    return video_recovery_failed(token, generation, opened ? "await_idr" : "await_open", 0);
}

static int prepare_video_chain(Child* http, Child* decoder, Child* hwv, Child* capture,
                               int center, int ana, int res720, unsigned session,
                               unsigned* generation, int restart)
{
    int fifo;
    if (unlink(NBT_VIDEO_CONTROL) && errno != ENOENT) return 0;
    if (unlink(NBT_VIDEO_STATUS) && errno != ENOENT) return 0;
    if (!restart) return 1;
    end(hwv);
    end(http);
    end(decoder);
    if (center) hmi_visible();
    fifo = open("annexb.fifo", O_RDONLY | O_NONBLOCK);
    if (fifo < 0) return 0;
    drain(fifo);
    close(fifo);
    return alive(capture) && !stopping &&
           start_video_chain(http, decoder, hwv, capture, center, ana, res720, session, ++*generation);
}

/* ---- main ------------------------------------------------------------------------------------------------------------ */

int main(int argc, char** argv)
{
    Child lease = {0, -1, 0, 0};   /* accessory_window: keeps the stock USB stack from claiming the phone */
    Child http = {0, -1, 0, 0};    /* fifo_http */
    Child decoder = {0, -1, 0, 0}; /* decode_runner -> NmeCmdLine */
    Child capture = {0, -1, 0, 0}; /* nbt_android_auto --capture-video: the Android Auto session */
    Child knob = {0, -1, 0, 0};    /* nbt_knob: iDrive controller -> input.fifo */
    Child cluster = {0, -1, 0, 0}; /* nbt_cluster: instrument-cluster navigation */
    Child hwv = {0, -1, 0, 0};     /* nbt_hwvideo: shows the video window in front of iDrive */
    (void)argv;
    int lock = -1, bus = -1, device, type, result = 0;
    int retry = 0;
    int clock_invalid = 0;
    long long stale_usb_until = -1;
    UsbDev stale_usb = {0, 0, 0, 0};
    int recovered = 0; /* pid of a native_service whose stale lock we took over */
    int gate = 0, res720 = 0, center = 0, ana = 0; /* mode switches */
    unsigned session = 0;
    char bus_text[16], device_text[16];

    if (argc != 1 || geteuid() != 0 || chdir(RUNTIME_DIR))
        return 2;
    signal(SIGTERM, stopped);
    signal(SIGINT, stopped);
    signal(SIGPIPE, SIG_IGN);
    lock = acquire_service_lock(&recovered);
    if (lock < 0) {
        perror("native_service: cannot acquire service lock");
        return 2;
    }
    /* stale FIFOs of a killed instance would make mkfifo fail below */
    unlink("annexb.fifo");
    plog_line("service start%s", 0, 0);
    if (recovered) {
        char d[64];
        snprintf(d, sizeof(d), "the previous native_service (pid %d) had died", recovered);
        incident("service-recovered", d, 0);
    }
    do {
        if (mkfifo("annexb.fifo", 0600))
            break;

        /* ---- environment for nbt_android_auto and the NBT-AAD core (read by the children) ---- */
        setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
        setenv("NBT_AA_TLS_CERT", RUNTIME_DIR "/cert.pem", 1);
        setenv("NBT_AA_TLS_KEY", RUNTIME_DIR "/key.pem", 1);
        setenv("NBT_AA_TLS_CA", RUNTIME_DIR "/ca.pem", 1);
        setenv("NBT_AA_TLS_ALLOW_DATE_ERRORS", access(PKG_DIR "tls-allow-date-errors", F_OK) ? "0" : "1", 1);
        /* Any phone: the phone's certificate must chain to ca.pem = Google Automotive Link root (valid until 2044), the root
         * behind every Android Auto phone; validity and key usage are still checked. No per-app leaf pin any more (the OnePlus
         * leaf sha256:893145f5... would break with another phone or an Android Auto app update). peer.pin restores a pin. */
        setenv("NBT_AA_TLS_PEER", "chain", 1);
        {
            FILE* f = fopen("peer.pin", "r");
            char pin[80];
            if (f) {
                if (fgets(pin, sizeof(pin), f)) {
                    size_t n = strlen(pin);
                    while (n && (pin[n - 1] == '\n' || pin[n - 1] == '\r'))
                        pin[--n] = 0;
                    if (n == 71 && !strncmp(pin, "sha256:", 7)) /* "sha256:" + 64 hex digits */
                        setenv("NBT_AA_TLS_PEER", pin, 1);
                }
                fclose(f);
            }
        }
        setenv("NBT_AA_CAPTURE_PREFIX", RUNTIME_DIR "/session", 1);
        setenv("NBT_AA_LIVE_FIFO", RUNTIME_DIR "/annexb.fifo", 1);
        setenv("NBT_AA_USB_RX_16K", access(PKG_DIR "usb-rx-16k", F_OK) == 0 ? "1" : "0", 1);
        /* identity the head unit reports to the phone in the service discovery response */
        setenv("NBT_SDR_IDENTITY", "1", 1);
        setenv("NBT_CAR_MAKE", "BMW", 1);
        setenv("NBT_CAR_MODEL", "F07", 1);
        /* Phone canvas 800x480 (NBT_VID_RES=1 in capture). The reference default insets 0,240,0,0 are meant for a 1280x720 canvas
         * and left the phone only the top 240 rows (vehicle 2026-11-06: picture in the upper half only). 0,180,0,0 leaves
         * 800x300 = the 8:3 shape of the 1280x480 display, stretched 1.6x both ways. Not overwritten when the caller sets it. */
        setenv("NBT_VID_INSETS", "0,180,0,0", 0);
        /* pad each H.264 access unit to 8 KB with a filler NAL so the decoder's byte buffers fill quickly (input lag) */
        setenv("NBT_AA_PAD", "8192", 0);
        {
            char fps[16] = "20";
            FILE* f = fopen(PKG_DIR "video.fps", "r");
            if (f) {
                if (!fgets(fps, sizeof(fps), f))
                    strcpy(fps, "20");
                fclose(f);
                fps[strcspn(fps, "\r\n ")] = 0;
            }
            setenv("NBT_AA_VIDEO_FPS", fps, 1);
            setenv("NBT_AA_VIDEO_GATE", access(PKG_DIR "video.gate.off", F_OK) ? "1" : "0", 1);
            setenv("NBT_AA_DROP_IDR", access(PKG_DIR "video.drop-idr", F_OK) ? "0" : "1", 1);
        }
        setenv("NBT_CAR_YEAR", "2014", 1);
        setenv("NBT_HU_MODEL", "HU_NBT", 1);
        set_audio_mode();
        /* USB IN may wait 8 s, followed by callback/abort grace and a bounded socket handoff. */
        setenv("NBT_RX_TIMEOUT_S", "15", 1);
        /* now playing (song / artist / state) for nbt_cluster's track line in the cluster / HUD */
        setenv("NBT_NOWPLAYING_FILE", RUNTIME_DIR "/nowplaying", 1);
        unlink("nowplaying");
        /* the car's master volume steers the Android Auto gain (nbt_knob -> "V" lines); aa-volume-off keeps 0 dB */
        setenv("NBT_AA_VOLUME", access(PKG_DIR "aa-volume-off", F_OK) ? "1" : "0", 1);

        /* ---- mode switches (files in the runtime directory) ---- */
        gate = access("gate.mode", F_OK) == 0;
        if (access("nbt_hwvideo", X_OK)) {
            summary_error("native_service: nbt_hwvideo is not executable");
            result = 2;
            break;
        }
        setenv("NBT_AA_TRAILING_AUD", access(PKG_DIR "video.trailing-aud", F_OK) == 0 ? "1" : "0", 1);
        /* res720 (hardware mode only): the phone sends 1280x720 and draws into rows 0..479 (1280x480, the display shape);
         * the decoder crops these rows. Sharper vertically than 800x300; the capture stays 800x480. */
        res720 = access("res720", F_OK) == 0;
        if (res720) {
            setenv("NBT_VID_RES", "2", 1);
            setenv("NBT_VID_INSETS", "0,240,0,0", 1);
        }
        /* center800 (hardware mode only, wins over res720; user request 2026-11-08): the phone draws the whole 800x480 canvas,
         * shown 1:1 in the middle of the 1280x480 display (black bars of 240 px left and right). No scaling at all: as sharp as
         * the video path allows (the capture is 800x480 anyway), instead of 800x300 stretched 1.6x both ways. */
        center = access("center800", F_OK) == 0;
        if (center) {
            res720 = 0;
            setenv("NBT_VID_RES", "1", 1);
            setenv("NBT_VID_INSETS", "0,0,0,0", 1);
        }
        /* anamorph (hardware mode only, user idea 2026-11-08): the phone is told that the pixels are 1.6x wider than tall
         * (VideoConfig pixel_aspect_ratio_e4 = 16000) and draws its whole 800x480 canvas squeezed horizontally; the GPU
         * stretches 800 -> 1280 only horizontally, so the picture fills the display with 480 instead of 300 rows.
         * This is the "wide" mode of the HMI page. */
        ana = !center && access("anamorph", F_OK) == 0;
        if (ana) {
            res720 = 0;
            setenv("NBT_VID_RES", "1", 1);
            setenv("NBT_VID_INSETS", "0,0,0,0", 1);
            setenv("NBT_VID_PAR", "16000", 0);
        }

        /* ---- processes that run for the whole service life ---- */
        {
            char* args[] = {"./accessory_window", "--owned-window", 0};
            lease = spawn(args, 0, "window.log");
        }
        usleep(500000);
        if (!alive(&lease)) {
            fprintf(stderr, "native_service: USB ownership lease failed to start\n");
            result = 2;
            break;
        }
        /* ---- one Android Auto session per loop pass ---- */
        while (!stopping && alive(&lease)) {
            char session_end[160] = "";
            char video_token[64];
            int video_started = 0, capture_state = SUMMARY_CAPTURE_NOT_STARTED, capture_evidence_safe = 1;
            long long session_began;
            /* Optional HMI gate (file gate.mode in the runtime directory): the phone is only touched after the Android Auto
             * page in the HMI was opened, which creates /fs/ram3/nbt-aa-request (see src/idrive/aa_entry_plugin.cpp). */
            if (gate && access(HMI_REQUEST_FILE, F_OK)) {
                find_phone(&bus, &device);
                report("waiting_for_hmi", session);
                sleep(1);
                continue;
            }
            type = find_phone(&bus, &device);
            if (stopping)
                break;
            if (stale_usb_until >= 0) {
                const enum fresh_usb_state fresh = fresh_usb_status(type, g_phone_present, bus, &stale_usb,
                                                                    ms(), stale_usb_until);
                if (fresh == FRESH_USB_WAIT && type != PHONE_INVENTORY_ERROR) {
                    report(type == PHONE_NONE ? "several_devices" : "connecting", session);
                    sleep(1);
                    continue;
                }
                if (fresh != FRESH_USB_WAIT) {
                    stale_usb_until = -1;
                    if (fresh == FRESH_USB_EXPIRED)
                        retry = 1;
                }
            }
            if (type == PHONE_INVENTORY_ERROR) {
                g_wired_stage = 0;
                report(clock_invalid ? "clock_invalid" : "connecting", session);
                sleep(1);
                continue;
            }
            if (clock_invalid) {
                clock_invalid = wait_for_clock(type, g_phone_present, time(NULL));
                if (clock_invalid && type != PHONE_NONE) {
                    report("clock_invalid", session);
                    sleep(1);
                    continue;
                }
            }
            if (!type) {
                (void)usb_retry_blocked(&retry, type, g_phone_present);
                report(g_phone_present ? "several_devices" : "waiting_for_phone", session);
                sleep(1);
                continue;
            }
            if (usb_retry_blocked(&retry, type, g_phone_present)) {
                report("replug_required", session);
                g_incident_session = session;
                incident("replug", "failed USB attempt; target continuity cannot be proven", 600000);
                sleep(2);
                continue;
            }

            /* A new connection attempt is an opportunity to recover a pending route, unlike idle waiting. */
            audio_route_cleanup();
            if (stopping)
                break;
            /* The capture owner switches a normal-mode candidate and observes re-enumeration itself. */
            if (type == PHONE_NORMAL) {
                char id[16];
                snprintf(id, sizeof(id), "%04x:%04x", found_v, found_p);
                setenv("NBT_PHONE_ID", id, 1);
            }

            /* step 3: the video chain for this session */
            g_wired_stage = 0;
            report("connecting", session);
            ++session;
            session_began = ms();
            snprintf(video_token, sizeof(video_token), "%ld-%u", (long)getpid(), session);
            unlink(NBT_VIDEO_CONTROL);
            unlink(NBT_VIDEO_STATUS);
            unlink("nav.state");
            setenv("NBT_AA_VIDEO_SESSION", video_token, 1);
            g_incident_session = session;
            report("starting_decoder", session);
            set_audio_mode();
            if (stopping)
                break;
            start_session_helpers(&knob, &cluster, access(PKG_DIR "cluster-off", F_OK) != 0);
            if (!stopping) {
                /* no leftover client of the shared io-nme from an earlier, abruptly ended session (only our own NmeCmdLine copy
                 * exists: the stock player works through mme/io-media-cinemo, never NmeCmdLine) */
                int r = system("slay -f -Q -s TERM NmeCmdLine >/dev/null 2>&1");
                (void)r;
                usleep(500000);
                if (!stopping)
                    r = system("slay -f -Q -s KILL NmeCmdLine >/dev/null 2>&1");
                (void)r;
                if (type == PHONE_ACCESSORY && found_aoa == AOA_PRODUCT_ACCESSORY_ADB)
                    setenv("NBT_AOA_PRODUCT", "2d01", 1);
                else
                    unsetenv("NBT_AOA_PRODUCT");
                video_started = start_video_chain(&http, &decoder, &hwv, NULL, center, ana, res720, session, 0);
            }

            /* step 4: the Android Auto session itself */
            if (!stopping && video_started) {
                char* args[] = {"./nbt_android_auto", type == PHONE_NORMAL ? "--connect-wired" : "--capture-video",
                                bus_text, device_text, 0};
                int previous_knob_mode = audio_knob_mode;
                int ready_pipe[2] = {-1, -1};
                Child empty_capture = {0, -1, 0, 0};
                capture = empty_capture;
                set_audio_mode(); /* again per session: a failed audio route falls back to Bluetooth */
                if (previous_knob_mode != audio_knob_mode && knob.pid) {
                    char* knob_args[] = {"./nbt_knob", 0};
                    end(&knob);
                    audio_route_cleanup_impl(1);
                    set_audio_mode();
                    setenv("LD_LIBRARY_PATH", SYSTEM_LIBRARY_PATH, 1);
                    knob = spawn(knob_args, 0, "knob.log");
                    setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
                }
                snprintf(bus_text, sizeof(bus_text), "%d", bus);
                snprintf(device_text, sizeof(device_text), "%d", device);
                {
                    char capname[40];
                    char ready_fd[24];
                    snprintf(capname, sizeof(capname), "capture-%u.log", session);
                    if (!access(PERSIST_DIR "/incident-logging", F_OK) &&
                        unlink(capname) && errno != ENOENT) {
                        summary_error("cannot clear previous capture log");
                        capture_evidence_safe = 0;
                    }
                    /* /opt/sys/lib last: liba2i_client.so (A2I audio output) and what it links */
                    setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH ":/opt/sys/lib", 1);
                    unlink("/fs/ram3/nbt-aa-media"); /* the phone's media state, written anew by this session */
                    if (socketpair(AF_UNIX, SOCK_STREAM, 0, ready_pipe) || ready_pipe[0] < 3 || ready_pipe[1] < 3 ||
                        fcntl(ready_pipe[0], F_SETFD, FD_CLOEXEC) < 0 ||
                        fcntl(ready_pipe[0], F_SETFL, O_NONBLOCK) < 0) {
                        perror("native_service: cannot create readiness pipe");
                    } else {
                        snprintf(ready_fd, sizeof(ready_fd), "%d", ready_pipe[1]);
                        if (setenv("NBT_AA_READY_FD", ready_fd, 1))
                            perror("native_service: cannot set readiness descriptor");
                        else
                            capture = spawn(args, 0, capname);
                    }
                    unsetenv("NBT_AA_READY_FD");
                    if (ready_pipe[1] >= 0) {
                        close(ready_pipe[1]);
                        ready_pipe[1] = -1;
                    }
                    if (capture.started_pid > 0) {
                        retry = 1;
                        capture_state = capture_evidence_safe ? SUMMARY_CAPTURE_CANDIDATE : SUMMARY_CAPTURE_UNAVAILABLE;
                    }
                    setenv("LD_LIBRARY_PATH", CINEMO_LIBRARY_PATH, 1);
                }
                report("connecting", session);
                {
                    long long began = ms(), last_hwv = ms(), last_persist = ms(), setup_started = ms();
                    unsigned hwv_restarts = 0;
                    unsigned video_generation = 0;
                    long long last_video_recovery = 0;
                    int recovery_failed = 0, session_ready = 0, readiness_failed = 0, usb_recovering = 1;
                    char terminal_event = 0;
                    const Child* ended = NULL;
                    const char* phone = getenv("NBT_PHONE_ID");
                    char detail[112];
                    snprintf(detail, sizeof(detail), "phone=%s capture_pid=%ld http_pid=%ld decoder_pid=%ld",
                             phone ? phone : "unknown", (long)capture.started_pid, (long)http.started_pid, (long)decoder.pid);
                    plog_line("session starting (%s)", detail, session);
                    while (!stopping) {
                        if (!alive(&lease)) {
                            ended = &lease;
                            result = 2;
                        } else if (!alive(&capture))
                            ended = &capture;
                        else if (!alive(&http))
                            ended = &http;
                        else if (!alive(&decoder))
                            ended = &decoder;
                        if (ready_pipe[0] >= 0) {
                            int events = read_capture_events(ready_pipe[0], &session_ready, &terminal_event);
                            if (events < 0 || ((events & 2) && !terminal_event &&
                                               ended != &lease && ended != &capture)) {
                                fprintf(stderr, "native_service: capture event channel failed\n");
                                readiness_failed = 1;
                                break;
                            }
                            if ((events & 1) && !terminal_event && ended != &lease && ended != &capture) {
                                retry = 0;
                                usb_recovering = 0;
                                if (!ended) {
                                    report("running", session);
                                    plog_line("session running (%s)", detail, session);
                                }
                            }
                            if ((events & 4) && !terminal_event && ended != &lease && ended != &capture) {
                                retry = 1;
                                usb_recovering = 1;
                                setup_started = ms();
                                report("connecting", session);
                            }
                            if ((events & CAPTURE_SETUP_CHANGED) && !(events & (1 | 2 | 4)) && !terminal_event && !ended &&
                                !session_ready)
                                report("connecting", session);
                            if ((events & 8) && !(events & 2) && !terminal_event &&
                                ended != &lease && ended != &capture) {
                                unsigned seen;
                                char state[32], ack = 'A';
                                ssize_t n;
                                int fault = video_recovery_read(NBT_VIDEO_STATUS, video_token, &seen, state,
                                                                sizeof(state)) &&
                                            seen == video_generation && !strcmp(state, "fault");
                                if (!usb_recovering ||
                                    !prepare_video_chain(&http, &decoder, &hwv, &capture, center, ana, res720,
                                                         session, &video_generation, ended != NULL || fault)) {
                                    fprintf(stderr, "native_service: cannot prepare video for USB recovery\n");
                                    recovery_failed = 1;
                                    break;
                                }
                                ended = NULL;
                                do { n = write(ready_pipe[0], &ack, 1); } while (n < 0 && errno == EINTR);
                                if (n != 1) {
                                    perror("native_service: cannot acknowledge USB recovery");
                                    readiness_failed = 1;
                                    break;
                                }
                                setup_started = ms();
                            }
                            if (events & 2) {
                                close(ready_pipe[0]);
                                ready_pipe[0] = -1;
                            }
                        }
                        if (usb_recovering && ended && ended != &capture && ended != &lease)
                            ended = NULL;
                        if (!usb_recovering && ended != &lease && alive(&capture)) {
                            unsigned seen;
                            char state[32];
                            int writer_fault = video_recovery_read(NBT_VIDEO_STATUS, video_token, &seen, state,
                                                                   sizeof(state)) &&
                                               seen == video_generation && !strcmp(state, "fault");
                            if ((ended && ended != &capture) || writer_fault) {
                                printf("AA_VIDEO_RECOVERY session=%s generation=%u cause=%s pid=%ld status=%d "
                                       "uptime_ms=%lld\n", video_token, video_generation,
                                       ended ? ended->name : "fifo_peer", ended ? (long)ended->started_pid : 0L,
                                       ended ? ended->status : -1, ms());
                                if ((last_video_recovery && ms() - last_video_recovery < 10000) ||
                                    !recover_video_chain(&http, &decoder, &hwv, &capture, center, ana,
                                                         res720, session, ++video_generation, video_token)) {
                                    recovery_failed = 1;
                                    break;
                                }
                                last_video_recovery = ms();
                                ended = NULL;
                                if (session_ready) report("running", session);
                                continue;
                            }
                        }
                        if (ended)
                            break;
                        if (capture_setup_expired(setup_started, ms(), session_ready)) {
                            fprintf(stderr, "native_service: capture setup deadline expired\n");
                            readiness_failed = 1;
                            break;
                        }
                        usleep(200000);
                        keep_reported(session);
                        /* "connected, but no picture": nbt_hwvideo gives up (exit 5) when VideoApp never acknowledged the
                         * video connection, or it died. The session and the phone are fine, so only the picture side is
                         * started again (at most every 10 s, 6 times per session) instead of leaving a black page that
                         * only a restart fixed. */
                        /* only while the Android Auto page is on screen: every start takes VideoApp's sink (StopVideo, Set
                         * source 0x16), which would interrupt the reverse camera or a DVD that made it give up */
                        if (!alive(&hwv) && hwv_restarts < 6 && ms() - last_hwv >= 10000 &&
                            access("/fs/ram3/nbt-aa-hidden", F_OK)) {
                            char line[64];
                            snprintf(line, sizeof(line), "%d",
                                     hwv.status >= 0 && WIFEXITED(hwv.status) ? WEXITSTATUS(hwv.status) : -1);
                            plog_line("nbt_hwvideo ended (exit %s): starting it again", line, session);
                            incident("no-picture", line, 60000);
                            hwv = start_hwvideo(center, session, ++hwv_restarts);
                            last_hwv = ms();
                        }
                        if (!unlink("stall")) { /* session saw no video for 15 s while the page was on screen */
                            plog_line("FREEZE no video for 15 s while Android Auto was on screen%s", 0, session);
                            incident("freeze", "no video frame for 15 s while the Android Auto page was on screen", 300000);
                        }
                        if (session_ready && ms() - last_persist >= 300000) {
                            last_persist = ms();
                            plog_line("session still running%s", 0, session);
                        }
                    }
                    if (!stopping) {
                        retry = usb_session_failed(ended == &capture, terminal_event);
                        if (ended == &capture && terminal_event == NBT_CAPTURE_END_CLOCK)
                            clock_invalid = 1;
                        if (ended == &capture && terminal_event == NBT_CAPTURE_END_USB_STALE) {
                            const long long now = ms();
                            if (now >= 0) {
                                stale_usb_until = now + NBT_USB_RECOVERY_OBSERVE_MS;
                                stale_usb.bus = bus;
                                stale_usb.v = type == PHONE_NORMAL ? found_v : 0;
                                stale_usb.p = type == PHONE_NORMAL ? found_p : 0;
                            } else
                                retry = 1;
                        }
                    }
                    if (!stopping && terminal_event == NBT_CAPTURE_END_UNSUPPORTED && type == PHONE_NORMAL) {
                        ignore_dev(bus, device, found_v, found_p);
                        report("unsupported_device", session);
                    }
                    if (recovery_failed) {
                        snprintf(detail, sizeof(detail), "video recovery failed generation=%u", video_generation);
                    } else if (readiness_failed) {
                        snprintf(detail, sizeof(detail), "readiness channel failed");
                    } else if (ended) {
                        const char* outcome = "status unavailable";
                        int code = -1;
                        if (ended->status >= 0 && WIFEXITED(ended->status)) {
                            outcome = "exit";
                            code = WEXITSTATUS(ended->status);
                        } else if (ended->status >= 0 && WIFSIGNALED(ended->status)) {
                            outcome = "signal";
                            code = WTERMSIG(ended->status);
                        }
                        if (terminal_event)
                            printf("AA_CAPTURE_OUTCOME event=%c authenticated=%d\n", terminal_event, session_ready);
                        snprintf(detail, sizeof(detail), "%s ended after %llds, pid=%ld %s=%d",
                                 ended->name ? ended->name : "unknown child", (ms() - began) / 1000,
                                 (long)ended->started_pid, outcome, code);
                    } else {
                        snprintf(detail, sizeof(detail), "service stopping after %llds, signal=%d", (ms() - began) / 1000,
                                 (int)stopping);
                    }
                    snprintf(session_end, sizeof(session_end), "%s, picture restarts %u", detail, hwv_restarts);
                    plog_line("session end: %s", session_end, session);
                    plog_tail("/fs/ram3/nbt-aa-plugin.log", "HMI plugin log");
                    if (ready_pipe[0] >= 0)
                        close(ready_pipe[0]);
                }
            }

            /* step 5: tear the chain down (video window first, so iDrive is visible again) */
            report("draining", session);
            end(&hwv);
            if (center)
                hmi_visible();
            /* An OUT transfer plus its packet terminator can each take the bounded USB wait. The capture observes the
             * signal, cancels outstanding URBs and joins first, so allow that path to finish rather than SIGKILLing the
             * process while io-usb still owns a callback. */
            end_after(&capture, 10000);
            if (*session_end && !stopping)
                incident("session-end", session_end, 30000);
            if (!*session_end)
                snprintf(session_end, sizeof(session_end), "%s after %llds",
                         stopping ? "service stopping during startup" : "video chain startup failed",
                         (ms() - session_began) / 1000);
            session_summary(session, session_end, capture_state);
            stop_session_helpers(&knob, &cluster);
            audio_route_cleanup();
            end(&http);
            {
                long long limit = ms() + 3000;
                while (alive(&decoder) && ms() < limit)
                    usleep(20000);
            }
            end(&decoder);
            if (clock_invalid && !stopping)
                report("clock_invalid", session);
            unlink(HTTP_READY_FILE);
            unlink(HTTP_LISTENING_FILE);
            /* Clear only the FIFO bytes left by this completed session. */
            {
                int fd = open("annexb.fifo", O_RDONLY | O_NONBLOCK);
                if (fd >= 0) {
                    drain(fd);
                    close(fd);
                }
            }
            if (!stopping)
                sleep(2);
        }
        if (!stopping && !alive(&lease)) {
            fprintf(stderr, "native_service: USB ownership lease ended unexpectedly\n");
            result = 2;
        }
    } while (0);

    end(&hwv);
    if (center)
        hmi_visible();
    end_after(&capture, 10000);
    audio_route_cleanup();
    end(&http);
    end(&decoder);
    stop_session_helpers(&knob, &cluster);
    audio_route_cleanup_impl(1);
    end(&lease);
    unlink("input.fifo");
    unlink("annexb.fifo");
    unlink(HTTP_READY_FILE);
    unlink(HTTP_LISTENING_FILE);
    plog_line("service stop%s", 0, session);
    report("stopped", session);
    unlink(HMI_STATE_FILE);
    unlink("service.lock");
    close(lock);
    return result;
}
