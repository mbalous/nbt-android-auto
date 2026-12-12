#include <limits.h>
#include <pthread.h>

static char test_control[512], test_status[512];
#define NBT_VIDEO_CONTROL test_control
#define NBT_VIDEO_STATUS test_status
#define main native_service_main
#include "../nbt_native_service.c"
#undef main

static void require_test(int ok, const char* message)
{
    if (!ok) {
        fprintf(stderr, "Video supervisor: %s\n", message);
        exit(1);
    }
}

static int create_marker(const char* path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    return fd >= 0 && close(fd) == 0;
}

struct writer_args { unsigned generation; const char* outcome; pid_t kill_pid; };

static void* fake_writer(void* context)
{
    const struct writer_args* args = (const struct writer_args*)context;
    unsigned generation;
    char state[32];
    int paused = 0;
    unsigned i;
    for (i = 0; i < 1000; ++i) {
        if (video_recovery_read(test_control, "session", &generation, state, sizeof(state)) &&
            generation == args->generation) {
            if (!paused && !strcmp(state, "pause")) {
                if (args->kill_pid) {
                    kill(args->kill_pid, SIGTERM);
                    return NULL;
                }
                require_test(video_recovery_publish(test_status, "session", generation, "paused"), "publish paused");
                paused = 1;
            } else if (paused && !strcmp(state, "ready")) {
                require_test(video_recovery_publish(test_status, "session", generation, args->outcome),
                             "publish recovery outcome");
                return NULL;
            }
        }
        usleep(10000);
    }
    return (void*)1;
}

int main(int argc, char** argv)
{
    char directory[] = "/tmp/nbt-supervisor-XXXXXX";
    char executable[4096];
    const char* names[] = {"fifo_http", "decode_runner", "nbt_hwvideo", "capture"};
    Child http = {0, -1, 0, 0}, decoder = {0, -1, 0, 0};
    Child hwv = {0, -1, 0, 0}, capture = {0, -1, 0, 0};
    char *http_args[] = {"./fifo_http", 0}, *decoder_args[] = {"./decode_runner", 0};
    char *capture_args[] = {"./capture", 0};
    pthread_t writer;
    int ok, passed, i;
    pid_t capture_pid, old_http;
    unsigned generation = 3;
    ssize_t length;
    void* thread_result;
    struct writer_args writer_args = {1, "running", 0};
    if (strstr(argv[0], "fifo_http")) {
        if (argc > 1) {
            if (argc != 4 || !access("fail-listener", F_OK) ||
                !access(argv[2], F_OK) || !access(argv[3], F_OK))
                return 2;
            usleep(300000);
            if (!create_marker(argv[3]))
                return 2;
        }
        for (;;)
            pause();
    }
    if (strstr(argv[0], "decode_runner") && argc > 1) {
        if (argc != 5 || strcmp(argv[4], "screen") || access(HTTP_LISTENING_FILE, F_OK) ||
            !create_marker(HTTP_READY_FILE))
            return 2;
    }
    if (strstr(argv[0], "decode_runner") || strstr(argv[0], "nbt_hwvideo") || strstr(argv[0], "/capture"))
        for (;;)
            pause();

    alarm(20);
    length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
    require_test(length > 0, "resolve test executable");
    executable[length] = 0;
    require_test(mkdtemp(directory) && chdir(directory) == 0, "create private test directory");
    snprintf(test_control, sizeof(test_control), "%s/control", directory);
    snprintf(test_status, sizeof(test_status), "%s/status", directory);
    for (i = 0; i < 4; ++i)
        require_test(symlink(executable, names[i]) == 0, "create fake video child");
    require_test(mkfifo("annexb.fifo", 0600) == 0, "create video pipe");
    http = spawn(http_args, 0, "old-http.log");
    decoder = spawn(decoder_args, 0, "old-decoder.log");
    capture = spawn(capture_args, 0, "capture.log");
    capture_pid = capture.pid;
    old_http = http.pid;
    require_test(capture_pid > 0 && old_http > 0, "spawn original session");
    g_last_report = LLONG_MAX / 2;
    require_test(create_marker(HTTP_LISTENING_FILE) && create_marker(HTTP_READY_FILE),
                 "seed stale readiness markers from the original session");
    require_test(pthread_create(&writer, NULL, fake_writer, &writer_args) == 0, "start fake video writer");
    ok = recover_video_chain(&http, &decoder, &hwv, &capture, 0, 0, 0, 1, 1, "session");
    require_test(pthread_join(writer, &thread_result) == 0, "join fake writer");
    passed = ok && !thread_result && alive(&capture) && capture.pid == capture_pid &&
             alive(&http) && http.pid != old_http && alive(&decoder);
    writer_args.generation = 2;
    writer_args.outcome = "failed";
    require_test(pthread_create(&writer, NULL, fake_writer, &writer_args) == 0, "start failed recovery writer");
    ok = recover_video_chain(&http, &decoder, &hwv, &capture, 0, 0, 0, 1, 2, "session");
    require_test(pthread_join(writer, &thread_result) == 0, "join failed recovery writer");
    passed = passed && !ok && !thread_result && alive(&capture) && capture.pid == capture_pid;
    old_http = http.pid;
    end(&http);
    require_test(video_recovery_publish(test_control, "session", generation, "pause") &&
                 video_recovery_publish(test_status, "session", generation, "fault"), "publish stale video state");
    ok = prepare_video_chain(&http, &decoder, &hwv, &capture, 0, 0, 0, 1, &generation, 1);
    passed = passed && ok && generation == 4 && alive(&capture) && capture.pid == capture_pid &&
             alive(&http) && http.pid != old_http && alive(&decoder) &&
             access(test_control, F_OK) && access(test_status, F_OK);
    writer_args.generation = 3;
    writer_args.kill_pid = capture_pid;
    require_test(pthread_create(&writer, NULL, fake_writer, &writer_args) == 0, "start USB loss simulation");
    ok = recover_video_chain(&http, &decoder, &hwv, &capture, 0, 0, 0, 1, 3, "session");
    require_test(pthread_join(writer, &thread_result) == 0, "join USB loss simulation");
    passed = passed && !ok && !thread_result && !alive(&capture);
    end(&http);
    end(&decoder);
    end(&hwv);
    end(&capture);

    require_test(create_marker("fail-listener"), "simulate early listener failure");
    ok = start_video_chain(&http, &decoder, &hwv, NULL, 0, 0, 0, 2, 0);
    require_test(!ok && !decoder.pid && access("decoder-2.0.log", F_OK) &&
                 access(HTTP_LISTENING_FILE, F_OK) && access(HTTP_READY_FILE, F_OK),
                 "a failed listener must not start a decoder or reuse stale readiness");
    end(&http);
    unlink("fail-listener");
    unlink("fifo-http-2.0.log");
    unlink("annexb.fifo");
    unlink(HTTP_READY_FILE);
    unlink(HTTP_LISTENING_FILE);
    unlink(test_control);
    unlink(test_status);
    unlink("old-http.log");
    unlink("old-decoder.log");
    unlink("capture.log");
    unlink("fifo-http-1.1.log");
    unlink("decoder-1.1.log");
    unlink("hwvideo-1.1.log");
    unlink("fifo-http-1.2.log");
    unlink("decoder-1.2.log");
    unlink("hwvideo-1.2.log");
    unlink("fifo-http-1.4.log");
    unlink("decoder-1.4.log");
    unlink("hwvideo-1.4.log");
    for (i = 0; i < 4; ++i)
        unlink(names[i]);
    require_test(chdir("/") == 0 && rmdir(directory) == 0, "remove private test directory");
    require_test(passed, "restart video children without replacing capture");
    puts("VIDEO_SUPERVISOR_RECOVERY_OK");
    return 0;
}
