#ifndef NBT_A2I_CLIENT_H
#define NBT_A2I_CLIENT_H

#include <stddef.h>
#include <stdint.h>

#pragma pack(push, 4)
typedef struct {
    uint32_t magic, direction, field_08, mode, buffer_size, channels, bytes_per_sample, sample_rate, field_20;
    const char* endpoint_name;
    uint32_t channel_type, field_2c, sample_bits, field_34, timeout_ms, reserved[4];
} NbtA2IClientConfig;
#pragma pack(pop)

#ifdef __cplusplus
extern "C" {
#endif

int A2I_Client_Open(void**, const NbtA2IClientConfig*);
int A2I_Client_Close(void**);
int A2I_Client_Start(void*);
int A2I_Client_GetNotification(void*);
int A2I_Client_GetBuffer(void*, void**, size_t*);
int A2I_Client_Out_Write(void*, const void*, size_t, uint32_t);
const char* A2I_Client_GetErrorDescription(int);

typedef int (*NbtA2IClientOpenFn)(void**, const NbtA2IClientConfig*);
typedef int (*NbtA2IClientHandleFn)(void*);
typedef int (*NbtA2IClientCloseFn)(void**);
typedef int (*NbtA2IClientGetBufferFn)(void*, void**, size_t*);
typedef int (*NbtA2IClientWriteFn)(void*, const void*, size_t, uint32_t);
typedef const char* (*NbtA2IClientErrorFn)(int);

#ifdef __cplusplus
}
#endif

typedef char NbtA2IClientConfigSize[
    (sizeof(NbtA2IClientConfig) == 72 + sizeof(const char*)) ? 1 : -1];

#endif
