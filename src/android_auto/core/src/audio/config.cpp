// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)
#include "audio/config.hpp"

namespace nbt {

namespace {

// A whole number (strtol base 0); unset or unparsable = def. Not clamped (envRange clamps).
int envInt(const char* name, int def) {
    const char* e = getenv(name);
    if (!e || !*e) return def;
    char* end = NULL;
    long v = strtol(e, &end, 0);
    return (end && end != e) ? (int)v : def;
}

} // namespace

BrowserConfig::BrowserConfig()
    : conn(kBrowserConnDefault), want_rate(48000), force_rate(0), idle_s(10), prompt_idle_ms(1000), wait_ms(30), preroll_ms(60),
      drift(true), drift_pi(true), prio(15), resampler_linear(false), speex_q(5), resampler_file("/tmp/nbt_resampler"),
      duck_db(-12),
      duck_attack_ms(80), duck_release_ms(500), duck_hold_ms(600), media_gain_db(0), guidance_gain_db(0),
      system_gain_db(0), defer_acks(true), underflow_reports(true), backlog_trim(false) {}

BrowserConfig readBrowserConfig() {
    BrowserConfig c;
    c.conn = (uint32_t)envHex("NBT_BROWSER_CONN", kBrowserConnDefault);
    c.want_rate = (uint32_t)envInt("NBT_BROWSER_RATE", 48000);
    {
        const int fr = envInt("NBT_BROWSER_FORCE_RATE", 0);
        c.force_rate = fr > 0 ? (uint32_t)fr : 0u;
    }
    c.idle_s = envInt("NBT_BROWSER_IDLE_S", 10);
    c.prompt_idle_ms = envInt("NBT_BROWSER_PROMPT_IDLE_MS", 1000);
    {
        // Above ~60 ms a wait could outlast what the device still holds when the mixer wakes (~92 ms).
        int w = envInt("NBT_BROWSER_WAIT_MS", 30);
        c.wait_ms = w < 0 ? 0u : (w > 60 ? 60u : (uint32_t)w);
    }
    // Pre-roll: a started stream plays once this much is queued (or its first audio has waited this long). The phone
    // sends in real time, so without it a stream has no cushion and every late frame is a hole.
    c.preroll_ms = (uint32_t)envRange("NBT_BROWSER_PREROLL_MS", 60, 0, 200);
    c.drift = envFlag("NBT_BROWSER_DRIFT") != 0;   // unset (-1) or on (1): correct media clock drift
    {
        // Which loop sets the trim: pi (default: holds the queue on target, its integral reads the phone's clock
        // error) or p (the proportional trim alone, ~0.1 ms off target per ppm of drift).
        const char* e = getenv("NBT_BROWSER_DRIFT_LOOP");
        c.drift_pi = !(e && strcmp(e, "p") == 0);
    }
    // Mixer thread priority: 15 by default, above the default 10 that the HMI and video threads compete at, below
    // the 21 of the USB reader. 0 = leave it alone. The car's own audio threads should stay above it (check with pidin).
    c.prio = (int)envRange("NBT_BROWSER_PRIO", 15, 0, 63);
    // Resampler: speexdsp by default (flat to ~19.5 kHz, no aliasing, no treble wobble under the drift trim);
    // NBT_BROWSER_RESAMPLER=linear goes back to linear interpolation.
    {
        const char* e = getenv("NBT_BROWSER_RESAMPLER");
        c.resampler_linear = (e && strcmp(e, "linear") == 0);
    }
    c.speex_q = (int)envRange("NBT_BROWSER_SPEEX_Q", 5, 0, 10);
    c.resampler_file = getenv("NBT_BROWSER_RESAMPLER_FILE");
    if (!c.resampler_file) c.resampler_file = "/tmp/nbt_resampler";
    c.duck_db = envInt("NBT_DUCK_DB", -12);
    c.duck_attack_ms = (uint32_t)envInt("NBT_DUCK_ATTACK_MS", 80);
    c.duck_release_ms = (uint32_t)envInt("NBT_DUCK_RELEASE_MS", 500);
    c.duck_hold_ms = (uint32_t)envInt("NBT_DUCK_HOLD_MS", 600);
    c.media_gain_db = envInt("NBT_MEDIA_GAIN_DB", 0);
    c.guidance_gain_db = envInt("NBT_GUIDANCE_GAIN_DB", 0);
    c.system_gain_db = envInt("NBT_SYSTEM_GAIN_DB", 0);
    // Deferred acks (default on): an AA audio frame is acked once the mixer has taken it, so the phone is paced by the
    // car's clock instead of running ahead on its own. Underflow reports (default on): tell the phone when a stream
    // ran dry (0x800b).
    c.defer_acks = envFlag("NBT_AA_DEFER_ACKS") != 0;
    c.underflow_reports = envFlag("NBT_AA_UNDERFLOW_REPORT") != 0;
    c.backlog_trim = envFlag("NBT_BROWSER_BACKLOG_TRIM") == 1;
    return c;
}

} // namespace nbt
