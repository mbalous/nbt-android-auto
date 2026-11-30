// Isolated A2I microphone worker. Descriptor 0 is the parent's lifetime pipe; descriptor 3 carries PCM.
#include "mic_resampler.hpp"
#include "mic_a2i.hpp"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {
typedef int (*OpenFn)(void**, const MicA2ICfg*);
typedef int (*HandleFn)(void*);
typedef int (*BufferFn)(void*, void**, size_t*);
typedef int (*CloseFn)(void**);

pthread_mutex_t stop_mutex = PTHREAD_MUTEX_INITIALIZER;
bool stopping = false;

bool stopRequested() {
    pthread_mutex_lock(&stop_mutex);
    const bool stop = stopping;
    pthread_mutex_unlock(&stop_mutex);
    return stop;
}

void emit(const int16_t* samples, size_t count, void* context) {
    if (stopRequested()) return;
    const size_t bytes = count * sizeof(*samples);
    ssize_t n;
    do { n = write(3, samples, bytes); } while (n < 0 && errno == EINTR);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (n != (ssize_t)bytes) {
        fprintf(stderr, "AA_MIC worker: PCM pipe write failed: %d\n", errno);
        *static_cast<bool*>(context) = true;
    }
}

void* capture(void*) {
    const char* library = "/opt/sys/lib/liba2i_client.so";
#ifdef NBT_MIC_TEST
    const char* test_library = getenv("NBT_MIC_TEST_LIBRARY");
    if (test_library && *test_library) library = test_library;
#endif
    void* lib = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "AA_MIC worker: dlopen failed: %s\n", dlerror()); _exit(3); }
    OpenFn open_client = (OpenFn)dlsym(lib, "A2I_Client_Open");
    HandleFn start = (HandleFn)dlsym(lib, "A2I_Client_Start");
    HandleFn stop = (HandleFn)dlsym(lib, "A2I_Client_Stop");
    HandleFn notify = (HandleFn)dlsym(lib, "A2I_Client_GetNotification");
    BufferFn get_buffer = (BufferFn)dlsym(lib, "A2I_Client_GetBuffer");
    CloseFn close_client = (CloseFn)dlsym(lib, "A2I_Client_Close");
    if (!open_client || !start || !stop || !notify || !get_buffer || !close_client) {
        fprintf(stderr, "AA_MIC worker: required A2I symbols missing\n");
        _exit(3);
    }
    struct Source { const char* name; unsigned rate, channels, pick; };
    const Source sources[] = {
        {"/output_mono_MIC_Prepro", 44100, 1, 0},
        {"/output_multich_0", 22050, 4, 1}
    };
    const uint32_t cookies[] = {0, 0x0ABABABAu};
    void* handle = 0;
    unsigned selected = 0;
    for (unsigned i = 0; i < sizeof(sources)/sizeof(sources[0]) && !handle && !stopRequested(); ++i) {
        for (unsigned j = 0; j < sizeof(cookies)/sizeof(cookies[0]) && !handle && !stopRequested(); ++j) {
            MicA2ICfg cfg;
            memset(&cfg, 0, sizeof(cfg));
            cfg.magic=0x02000000; cfg.direction=1; cfg.field_08=1; cfg.mode=2; cfg.buffer_size=2048;
            cfg.channels=sources[i].channels; cfg.bytes_per_sample=2; cfg.sample_rate=sources[i].rate;
            cfg.endpoint_name=sources[i].name; cfg.channel_type=cfg.channels==1?0:1;
            cfg.field_34=cookies[j]; cfg.timeout_ms=2000;
            void* candidate=0;
            const int rc=open_client(&candidate, &cfg);
            if (!rc && candidate) { handle=candidate; selected=i; }
            else fprintf(stderr, "AA_MIC worker: open %s failed rc=%d\n", sources[i].name, rc);
        }
    }
    if (!handle) {
        if (stopRequested()) return 0;
        _exit(3);
    }
    bool failed = false, started = false;
    if (!stopRequested()) {
        const int rc=start(handle);
        if (rc) {
            fprintf(stderr, "AA_MIC worker: A2I start failed rc=%d\n", rc);
            failed = true;
        } else {
            started = true;
            const Source& source=sources[selected];
            fprintf(stderr, "AA_MIC worker: capturing %s at %u Hz channel %u\n", source.name, source.rate, source.pick+1);
            bool output_failed = false;
            MicResampler converter(source.rate, source.channels, (int)source.pick, 4, emit, &output_failed);
            while (!stopRequested()) {
                const int status=notify(handle);
                if (stopRequested()) break;
                if (status) { fprintf(stderr, "AA_MIC worker: notification failed rc=%d\n", status); failed=true; break; }
                void* buffer=0; size_t bytes=0;
                const int result=get_buffer(handle, &buffer, &bytes);
                if (stopRequested()) break;
                if (result || !buffer || !bytes || bytes > 1048576 || bytes % (sizeof(int16_t)*source.channels)) {
                    fprintf(stderr, "AA_MIC worker: invalid capture buffer rc=%d size=%lu\n", result, (unsigned long)bytes);
                    failed=true; break;
                }
                converter.feed(static_cast<const int16_t*>(buffer), bytes/(sizeof(int16_t)*source.channels));
                if (output_failed) { failed=true; break; }
            }
        }
    }
    if (failed) alarm(1);
    if (started) {
        const int stop_result=stop(handle);
        if (stop_result) {
            fprintf(stderr, "AA_MIC worker: A2I stop failed rc=%d\n", stop_result);
            failed=true;
        }
    }
    const int close_result=close_client(&handle);
    if (close_result) {
        fprintf(stderr, "AA_MIC worker: A2I close failed rc=%d\n", close_result);
        failed=true;
    }
    if (failed) _exit(3);
    return 0;
}
}

int main() {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGALRM, SIG_DFL);
    const int flags=fcntl(3, F_GETFL);
    if (flags<0 || fcntl(3, F_SETFL, flags|O_NONBLOCK)<0) {
        fprintf(stderr, "AA_MIC worker: cannot configure PCM pipe\n");
        return 2;
    }
    char start=0;
    ssize_t n;
    do { n=read(0, &start, 1); } while (n<0 && errno==EINTR);
    if (n!=1 || start!='S') return 2;
    pthread_t thread;
    const int rc=pthread_create(&thread, 0, capture, 0);
    if (rc) { fprintf(stderr, "AA_MIC worker: pthread_create rc=%d\n", rc); return 2; }
    char command;
    do { n=read(0, &command, 1); } while (n<0 && errno==EINTR);
    if (n<0) fprintf(stderr, "AA_MIC worker: lifetime pipe read failed: %d\n", errno);
    pthread_mutex_lock(&stop_mutex);
    stopping=true;
    pthread_mutex_unlock(&stop_mutex);
    // A2I may block indefinitely, including during close.
    alarm(1);
    const int joined=pthread_join(thread, 0);
    if (joined) fprintf(stderr, "AA_MIC worker: pthread_join failed rc=%d\n", joined);
    return !joined && (n==0 || (n==1 && command=='Q')) ? 0 : 2;
}
