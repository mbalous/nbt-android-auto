// Isolated A2I microphone worker. Descriptor 0 is the parent's lifetime pipe; descriptor 3 carries PCM.
#include "mic_resampler.hpp"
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
#pragma pack(push, 4)
struct A2ICfg {
    uint32_t magic, direction, field_08, mode, buffer_size, channels, bytes_per_sample, sample_rate, field_20;
    const char* endpoint_name;
    uint32_t channel_type, field_2c, sample_bits, field_34, timeout_ms, reserved[4];
};
#pragma pack(pop)
typedef int (*OpenFn)(void**, const A2ICfg*);
typedef int (*HandleFn)(void*);
typedef int (*BufferFn)(void*, void**, size_t*);

void emit(const int16_t* samples, size_t count, void*) {
    const size_t bytes = count * sizeof(*samples);
    ssize_t n;
    do { n = write(3, samples, bytes); } while (n < 0 && errno == EINTR);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (n != (ssize_t)bytes) {
        fprintf(stderr, "AA_MIC worker: PCM pipe write failed: %d\n", errno);
        _exit(4);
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
    HandleFn notify = (HandleFn)dlsym(lib, "A2I_Client_GetNotification");
    BufferFn get_buffer = (BufferFn)dlsym(lib, "A2I_Client_GetBuffer");
    if (!open_client || !start || !notify || !get_buffer) {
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
    for (unsigned i = 0; i < sizeof(sources)/sizeof(sources[0]) && !handle; ++i) {
        for (unsigned j = 0; j < sizeof(cookies)/sizeof(cookies[0]) && !handle; ++j) {
            A2ICfg cfg;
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
    if (!handle) _exit(3);
    const int rc=start(handle);
    if (rc) { fprintf(stderr, "AA_MIC worker: A2I start failed rc=%d\n", rc); _exit(3); }
    const Source& source=sources[selected];
    fprintf(stderr, "AA_MIC worker: capturing %s at %u Hz channel %u\n", source.name, source.rate, source.pick+1);
    MicResampler converter(source.rate, source.channels, (int)source.pick, 4, emit, 0);
    for (;;) {
        const int status=notify(handle);
        if (status) { fprintf(stderr, "AA_MIC worker: notification failed rc=%d\n", status); _exit(3); }
        void* buffer=0; size_t bytes=0;
        const int result=get_buffer(handle, &buffer, &bytes);
        if (result || !buffer || !bytes || bytes > 1048576 || bytes % (sizeof(int16_t)*source.channels)) {
            fprintf(stderr, "AA_MIC worker: invalid capture buffer rc=%d size=%lu\n", result, (unsigned long)bytes);
            _exit(3);
        }
        converter.feed(static_cast<const int16_t*>(buffer), bytes/(sizeof(int16_t)*source.channels));
    }
    return 0;
}
}

int main() {
    signal(SIGPIPE, SIG_IGN);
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
    // Terminate the entire process even if the A2I thread is blocked.
    _exit(n==0 || (n==1 && command=='Q') ? 0 : 2);
}
