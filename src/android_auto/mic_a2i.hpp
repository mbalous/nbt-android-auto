// A2I client configuration layout shared with the host fake.
#ifndef NBT_MIC_A2I_HPP
#define NBT_MIC_A2I_HPP
#include <stdint.h>
#pragma pack(push, 4)
struct MicA2ICfg {
    uint32_t magic, direction, field_08, mode, buffer_size, channels, bytes_per_sample, sample_rate, field_20;
    const char* endpoint_name;
    uint32_t channel_type, field_2c, sample_bits, field_34, timeout_ms, reserved[4];
};
#pragma pack(pop)
#endif
