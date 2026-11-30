#include "../mic_resampler.hpp"
#include <assert.h>
#include <math.h>
#include <vector>

static void collect(const int16_t* samples, size_t count, void* user) {
    std::vector<int16_t>& out = *static_cast<std::vector<int16_t>*>(user);
    out.insert(out.end(), samples, samples + count);
}

int main() {
    std::vector<int16_t> out, split;
    MicResampler bad_rate(48000, 1, 0, 1, collect, &out);
    MicResampler bad_channel(22050, 1, -1, 1, collect, &out);
    MicResampler bad_gain(22050, 1, 0, 17, collect, &out);
    assert(!bad_rate.valid() && !bad_channel.valid() && !bad_gain.valid());

    std::vector<int16_t> input(44100 * 4);
    for (size_t i = 0; i < 44100; ++i) {
        input[4*i] = 10000;
        input[4*i+1] = -10000;
        input[4*i+2] = 12000;
        input[4*i+3] = 30000;
    }
    MicResampler avg(44100, 4, -1, 4, collect, &out);
    avg.feed(&input[0], 44100);
    assert(out.size() == 15872);
    for (size_t i = 0; i < out.size(); ++i) assert(out[i] == 0);

    out.clear();
    MicResampler selected(44100, 4, 2, 4, collect, &out);
    MicResampler partitioned(44100, 4, 2, 4, collect, &split);
    selected.feed(&input[0], 44100);
    for (size_t i = 0; i < 44100; i += 147)
        partitioned.feed(&input[4*i], 147);
    assert(out == split && out.size() == 15872);
    assert(out.back() == 32767);

    out.clear();
    for (size_t i = 0; i < 22050; ++i)
        input[i] = (int16_t)(12000.0 * sin(2.0 * 3.14159265358979323846 * 10000.0 * i / 22050.0));
    MicResampler filtered(22050, 1, 0, 1, collect, &out);
    filtered.feed(&input[0], 22050);
    assert(out.size() == 15872);
    double energy = 0;
    for (size_t i = 512; i < out.size(); ++i) energy += (double)out[i] * out[i];
    assert(sqrt(energy / (out.size() - 512)) < 3000.0);
}
