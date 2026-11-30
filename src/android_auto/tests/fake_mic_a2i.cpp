#include "../mic_a2i.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int16_t samples[1024];

extern "C" int A2I_Client_Open(void** handle, const MicA2ICfg* cfg) {
    const char* mode=getenv("TEST_MIC_MODE");
    if (mode && (!strcmp(mode, "open-fail") ||
                 (!strcmp(mode, "fallback") && cfg->channels==1))) return 5;
    const char* marker=getenv("TEST_MIC_MARKER");
    FILE* f=marker ? fopen(marker,"w") : 0;
    if (!f) return 6;
    fprintf(f,"%s\n",cfg->endpoint_name);
    fclose(f);
    for (size_t i=0; i<sizeof(samples)/sizeof(samples[0]); ++i)
        samples[i]=cfg->channels==1 || i%cfg->channels==1 ? 2000 : 0;
    *handle=(void*)1;
    return 0;
}
extern "C" int A2I_Client_Start(void*) {
    const char* mode=getenv("TEST_MIC_MODE");
    return mode && !strcmp(mode,"start-fail") ? 7 : 0;
}
extern "C" int A2I_Client_Stop(void*) {
    const char* marker=getenv("TEST_MIC_STOPPED");
    FILE* f=marker ? fopen(marker,"w") : 0;
    if (marker && !f) return 9;
    if (f) fclose(f);
    const char* mode=getenv("TEST_MIC_MODE");
    return mode && !strcmp(mode,"stop-fail") ? 10 : 0;
}
extern "C" int A2I_Client_Close(void** handle) {
    const char* marker=getenv("TEST_MIC_CLOSED");
    FILE* f=marker ? fopen(marker,"w") : 0;
    if (marker && !f) return 9;
    if (f) fclose(f);
    *handle=0;
    const char* mode=getenv("TEST_MIC_MODE");
    return mode && !strcmp(mode,"close-fail") ? 11 : 0;
}
extern "C" int A2I_Client_GetNotification(void*) {
    const char* mode=getenv("TEST_MIC_MODE");
    if (mode && !strcmp(mode,"notify-fail")) return 8;
    if (mode && !strcmp(mode,"blocked")) {
        const char* marker=getenv("TEST_MIC_BLOCKED");
        FILE* f=marker ? fopen(marker,"w") : 0;
        if (marker && !f) return 9;
        if (f) fclose(f);
        for (;;) pause();
    }
    usleep(10000);
    return 0;
}
extern "C" int A2I_Client_GetBuffer(void*, void** buffer, size_t* bytes) {
    *buffer=samples;
    *bytes=sizeof(samples);
    return 0;
}
