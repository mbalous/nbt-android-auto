#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#pragma pack(push, 4)
struct A2ICfg {
    uint32_t magic, direction, field_08, mode, buffer_size, channels, bytes_per_sample, sample_rate, field_20;
    const char* endpoint_name;
    uint32_t channel_type, field_2c, sample_bits, field_34, timeout_ms, reserved[4];
};
#pragma pack(pop)
static int16_t samples[1024];

extern "C" int A2I_Client_Open(void** handle, const A2ICfg* cfg) {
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
extern "C" int A2I_Client_GetNotification(void*) {
    const char* mode=getenv("TEST_MIC_MODE");
    if (mode && !strcmp(mode,"notify-fail")) return 8;
    if (mode && !strcmp(mode,"blocked")) for (;;) pause();
    usleep(10000);
    return 0;
}
extern "C" int A2I_Client_GetBuffer(void*, void** buffer, size_t* bytes) {
    *buffer=samples;
    *bytes=sizeof(samples);
    return 0;
}
