#include <limits.h>

#define CLUSTER_LOG "cluster.log"
#define HMI_STATE_FILE "hmi-state"
#define WATCH_SCRIPT "watch.sh"
#define main native_service_main
#include "../nbt_native_service.c"
#undef main

static void require_test(int ok, const char* message)
{
    if (!ok) {
        fprintf(stderr, "Session helpers: %s\n", message);
        exit(1);
    }
}

int main(int argc, char** argv)
{
    char directory[] = "/tmp/nbt-helpers-XXXXXX";
    char executable[PATH_MAX];
    Child knob = {0, -1, 0, 0}, cluster = {0, -1, 0, 0};
    Child http = {0, -1, 0, 0}, decoder = {0, -1, 0, 0}, video = {0, -1, 0, 0};
    pid_t knob_pid, cluster_pid;
    pid_t watcher_pid;
    ssize_t length;
    FILE* file;
    char argument[32];
    long owner;
    int i;
    (void)argc;
    if (strstr(argv[0], "nbt_knob") || strstr(argv[0], "nbt_cluster"))
        for (;;)
            pause();

    alarm(20);
    length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    require_test(length > 0, "resolve test executable");
    executable[length] = 0;
    require_test(mkdtemp(directory) && chdir(directory) == 0, "create private test directory");
    require_test(symlink(executable, "nbt_knob") == 0 && symlink(executable, "nbt_cluster") == 0,
                 "create fake helpers");
    file = fopen(WATCH_SCRIPT, "w");
    require_test(file && fputs("printf '%s %s\\n' \"$1\" \"$2\" > watch.args\n"
                               "trap 'exit 0' TERM INT\nwhile :; do sleep 1; done\n", file) >= 0 &&
                 !fclose(file), "create fake watcher");

    report("waiting_for_phone", 0);
    require_test(!g_log_watcher.pid, "no diagnostic watcher while idle");
    report("connecting", 0);
    watcher_pid = g_log_watcher.pid;
    require_test(watcher_pid > 0, "start diagnostic watcher for connection");
    for (i = 0; i < 100 && access("watch.args", F_OK); ++i)
        usleep(10000);
    file = fopen("watch.args", "r");
    require_test(file && fscanf(file, "%31s %ld", argument, &owner) == 2 && !fclose(file) &&
                 !strcmp(argument, "--watch") && owner == (long)getpid(), "watcher receives service identity");
    report("running", 1);
    require_test(g_log_watcher.pid == watcher_pid && alive(&g_log_watcher), "retain one watcher for a session");
    report("waiting_for_phone", 1);
    require_test(!g_log_watcher.pid && waitpid(watcher_pid, NULL, WNOHANG) == -1 && errno == ECHILD,
                 "stop and reap watcher on idle");
    report("connecting", 1);
    require_test(g_log_watcher.pid > 0, "restart watcher for a later connection");
    report("stopped", 1);
    require_test(!g_log_watcher.pid, "stop watcher on shutdown");

    stopping = SIGTERM;
    start_session_helpers(&knob, &cluster, 1);
    require_test(!knob.pid && !cluster.pid && access("input.fifo", F_OK) != 0,
                 "cancelled startup launches no helpers");
    require_test(!start_video_chain(&http, &decoder, &video, NULL, 0, 0, 0, 0, 1, 0) &&
                 !http.pid && !decoder.pid && !video.pid,
                 "cancelled startup launches no video processes");
    stopping = 0;
    start_session_helpers(&knob, &cluster, 0);
    require_test(knob.pid > 0 && !cluster.pid && !access("input.fifo", F_OK),
                 "start knob without disabled cluster");
    knob_pid = knob.pid;
    stop_session_helpers(&knob, &cluster);
    require_test(!knob.pid && !cluster.pid && access("input.fifo", F_OK) != 0 &&
                 waitpid(knob_pid, NULL, WNOHANG) == -1 && errno == ECHILD,
                 "stop and reap helper and remove FIFO");

    start_session_helpers(&knob, &cluster, 1);
    require_test(knob.pid > 0 && cluster.pid > 0, "start both session helpers");
    knob_pid = knob.pid;
    cluster_pid = cluster.pid;
    stop_session_helpers(&knob, &cluster);
    require_test(!knob.pid && !cluster.pid && access("input.fifo", F_OK) != 0,
                 "stop both session helpers");
    require_test(waitpid(knob_pid, NULL, WNOHANG) == -1 && errno == ECHILD &&
                 waitpid(cluster_pid, NULL, WNOHANG) == -1 && errno == ECHILD,
                 "reap both children");
    stop_session_helpers(&knob, &cluster);
    require_test(!unlink("nbt_knob") && !unlink("nbt_cluster"), "remove fake helpers");
    require_test(!unlink("knob.log") || errno == ENOENT, "remove knob log");
    require_test(!unlink("cluster.log") || errno == ENOENT, "remove cluster log");
    require_test(!unlink("watch.sh") && !unlink("watch.args") && !unlink("log-watch.log") &&
                 !unlink("status.txt") && !unlink("hmi-state"), "remove watcher fixtures");
    require_test(!chdir("/") && !rmdir(directory),
                 "remove test files");
    puts("SESSION_HELPERS_OK");
    return 0;
}
