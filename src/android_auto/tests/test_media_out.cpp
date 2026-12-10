#include "../aa_media_out.hpp"
#include "../core/src/volume.hpp"
#include <assert.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

namespace {
int allocations = 0, libraryRefs = 0, outputs = 0;
int failAllocation = -1;
bool failOpen = false, failSymbol = false, failThread = false;

void* testCalloc(size_t count, size_t size) {
    if (failAllocation == 0) return 0;
    if (failAllocation > 0) --failAllocation;
    void* p = calloc(count, size);
    if (p) ++allocations;
    return p;
}
void testFree(void* p) {
    if (p) --allocations;
    free(p);
}
void* testDlopen(const char*, int) { ++libraryRefs; return &libraryRefs; }
int testDlclose(void* p) { assert(p == &libraryRefs); --libraryRefs; return 0; }
void* testDlsym(void*, const char*);
int testPthreadCreate(pthread_t* thread, const pthread_attr_t* attr,
                      void* (*entry)(void*), void* arg) {
    if (failThread) return 1;
    return pthread_create(thread, attr, entry, arg);
}
}

#define calloc testCalloc
#define free testFree
#define dlopen testDlopen
#define dlclose testDlclose
#define dlsym testDlsym
#define pthread_create testPthreadCreate
#include "../aa_media_out.cpp"
#undef calloc
#undef free
#undef dlopen
#undef dlclose
#undef dlsym
#undef pthread_create

namespace {
int testOpen(void** handle, const nbt::mediaout::A2ICfg*) {
    if (failOpen) return 1;
    ++outputs;
    *handle = &outputs;
    return 0;
}
int testClose(void** handle) { --outputs; *handle = 0; return 0; }
int testNotify(void*) { return 0; }
int testGetBuffer(void*, void**, size_t*) { return 0x14; }
int testWrite(void*, const void*, size_t, uint32_t) { return 0; }
void* testDlsym(void* lib, const char* name) {
    assert(lib == &libraryRefs);
    if (failSymbol) return 0;
    if (!strcmp(name, "A2I_Client_Open")) return (void*)testOpen;
    if (!strcmp(name, "A2I_Client_Close")) return (void*)testClose;
    if (!strcmp(name, "A2I_Client_GetNotification")) return (void*)testNotify;
    if (!strcmp(name, "A2I_Client_GetBuffer")) return (void*)testGetBuffer;
    if (!strcmp(name, "A2I_Client_Out_Write")) return (void*)testWrite;
    return 0;
}
void expectReleased() {
    assert(allocations == 0);
    assert(libraryRefs == 0);
    assert(outputs == 0);
}
void* deliverAudio(void*) {
    const int16_t pcm[] = {100, -100};
    for (int i = 0; i < 1000; ++i)
        nbt::mediaout::onAudio(9, (const uint8_t*)pcm, sizeof(pcm));
    return 0;
}
}

int main() {
    using namespace nbt::mediaout;
    unsetenv("NBT_AA_PROMPT_OUT");
    for (int attempt = 0; attempt < 4; ++attempt) {
        assert(start("test"));
        assert(start("test"));
        assert(allocations == 3 && libraryRefs == 1 && outputs == 1);
        const uint8_t channels[] = {9, 8, 16};
        const int16_t pcm[] = {100, -100, 200, -200};
        for (unsigned i = 0; i < sizeof(channels); ++i) {
            assert(g_s[i].count == 0 && g_s[i].in == 0);
            onState(channels[i], true, 48000, 2);
            onAudio(channels[i], (const uint8_t*)pcm, sizeof(pcm));
            assert(g_s[i].count == 2);
        }
        pthread_t producer;
        assert(pthread_create(&producer, 0, deliverAudio, 0) == 0);
        stop();
        assert(pthread_join(producer, 0) == 0);
        onState(9, false, 0, 0);
        stop();
        expectReleased();
    }
    failSymbol = true;
    assert(!start("test"));
    expectReleased();
    failSymbol = false;
    failOpen = true;
    assert(!start("test"));
    expectReleased();
    failOpen = false;
    for (int i = 0; i < 3; ++i) {
        failAllocation = i;
        assert(!start("test"));
        stop();
        expectReleased();
    }
    failAllocation = -1;
    failThread = true;
    assert(!start("test"));
    stop();
    expectReleased();
    failThread = false;
    assert(start("test"));
    stop();
    expectReleased();
    puts("Mediaout restart and failed-start cleanup passed");
}
