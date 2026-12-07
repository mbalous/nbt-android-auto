#include <sys/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <string.h>

static volatile sig_atomic_t stopping;
static unsigned idle_cleanups, shutdown_cleanups, waits;
static time_t clock_offset;

static int fake_clock_gettime(clockid_t id, struct timespec* value)
{
    int rc = clock_gettime(id, value);
    if (!rc && id == CLOCK_MONOTONIC)
        value->tv_sec += clock_offset;
    return rc;
}

static unsigned fake_sleep(unsigned seconds)
{
    (void)seconds;
    clock_offset += 16;
    if (++waits == 3)
        stopping = SIGTERM;
    return 0;
}

static FILE* fake_popen(const char* command, const char* mode)
{
    FILE* file;
    (void)command;
    (void)mode;
    file = tmpfile();
    if (file) {
        fputs("USB 0\n", file);
        rewind(file);
    }
    return file;
}

static int fake_pclose(FILE* file) { return fclose(file); }
static uid_t fake_geteuid(void) { return 0; }
static int fake_system(const char* command)
{
    if (strstr(command, "audioconn -r")) {
        if (stopping) ++shutdown_cleanups;
        else ++idle_cleanups;
    }
    return 1;
}

#define clock_gettime fake_clock_gettime
#define sleep fake_sleep
#define popen fake_popen
#define pclose fake_pclose
#define geteuid fake_geteuid
#define system fake_system
#define main native_service_main
#include "../nbt_native_service.c"
#undef main

static void require_test(int ok, const char* message)
{
    if (!ok) {
        fprintf(stderr, "Idle audio cleanup: %s\n", message);
        exit(1);
    }
}

int main(int argc, char** argv)
{
    char executable[4096];
    ssize_t length;
    FILE* file;
    char* service_argv[] = {"native_service", NULL};
    int fail_lease;
    if (strstr(argv[0], "accessory_window")) {
        if (getenv("TEST_LEASE_FAIL"))
            return 0;
        for (;;)
            pause();
    }
    fail_lease = argc > 1 && !strcmp(argv[1], "--fail-lease");
    if (fail_lease)
        setenv("TEST_LEASE_FAIL", "1", 1);
    alarm(20);
    length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    require_test(length > 0, "resolve test executable");
    executable[length] = 0;
    require_test(!mkdir(RUNTIME_DIR, 0700) && !chdir(RUNTIME_DIR), "create private runtime");
    require_test(!symlink(executable, "accessory_window") && !symlink(executable, "nbt_hwvideo") &&
                 !symlink(executable, "audioconn"), "create fake executables");
    file = fopen("audio-route.built", "w");
    require_test(file && fputs("0xb8\n", file) >= 0 && !fclose(file), "create pending route");
    if (fail_lease) {
        require_test(native_service_main(1, service_argv) == 2 && !waits,
                     "failed lease stops the supervisor with an error");
    } else {
        require_test(native_service_main(1, service_argv) == 0, "run idle supervisor");
        require_test(waits == 3 && !idle_cleanups && shutdown_cleanups && !g_log_watcher.started_pid &&
                     !access("audio-route.built", F_OK),
                     "no idle retries; preserve failed cleanup for later");
    }
    puts("IDLE_AUDIO_CLEANUP_OK");
    return 0;
}
