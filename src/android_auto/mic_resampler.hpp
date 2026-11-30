// PCM conversion for the opt-in A2I microphone path. No audio is stored on disk.
#ifndef NBT_MIC_RESAMPLER_HPP
#define NBT_MIC_RESAMPLER_HPP

#include <math.h>
#include <stddef.h>
#include <stdint.h>

class MicResampler {
public:
    typedef void (*Sink)(const int16_t*, size_t, void*);
    enum { kOutputRate = 16000, kChunkSamples = 256 };

    // pick is a zero-based channel, or -1 to average channels 0 and 1.
    MicResampler(unsigned rate, unsigned channels, int pick, unsigned gain, Sink sink, void* user)
        : rate_(rate), channels_(channels), pick_(pick), gain_(gain), sink_(sink), user_(user),
          valid_((rate == 22050 || rate == 44100) && channels >= 1 && channels <= 8 &&
                 (pick >= 0 ? (unsigned)pick < channels : pick == -1 && channels >= 2) &&
                 gain >= 1 && gain <= 16 && sink), b0_(0), b1_(0), b2_(0), a1_(0), a2_(0),
          z1_(0), z2_(0), previous_(0), have_previous_(false), phase_(0), used_(0) {
        if (!valid_) return;
        const double w = 2.0 * 3.14159265358979323846 * 7000.0 / rate_;
        const double alpha = sin(w) / (2.0 * 0.7071067811865476);
        const double a0 = 1.0 + alpha;
        b0_ = (1.0 - cos(w)) / (2.0 * a0);
        b1_ = 2.0 * b0_;
        b2_ = b0_;
        a1_ = -2.0 * cos(w) / a0;
        a2_ = (1.0 - alpha) / a0;
    }

    bool valid() const { return valid_; }

    void feed(const int16_t* samples, size_t frames) {
        if (!valid_ || !samples) return;
        for (size_t i = 0; i < frames; ++i, samples += channels_) {
            const double x = pick_ < 0 ? ((int)samples[0] + (int)samples[1]) / 2.0 : samples[pick_];
            const double current = b0_ * x + z1_;
            z1_ = b1_ * x - a1_ * current + z2_;
            z2_ = b2_ * x - a2_ * current;
            if (!have_previous_) { previous_ = current; have_previous_ = true; }
            while (phase_ < kOutputRate) {
                double value = (previous_ + (current - previous_) * phase_ / kOutputRate) * gain_;
                if (value > 32767.0) value = 32767.0;
                if (value < -32768.0) value = -32768.0;
                out_[used_++] = (int16_t)value;
                if (used_ == kChunkSamples) {
                    sink_(out_, used_, user_);
                    used_ = 0;
                }
                phase_ += rate_;
            }
            phase_ -= kOutputRate;
            previous_ = current;
        }
    }

private:
    unsigned rate_, channels_;
    int pick_;
    unsigned gain_;
    Sink sink_;
    void* user_;
    bool valid_;
    double b0_, b1_, b2_, a1_, a2_, z1_, z2_, previous_;
    bool have_previous_;
    unsigned phase_;
    int16_t out_[kChunkSamples];
    size_t used_;
};

#endif
