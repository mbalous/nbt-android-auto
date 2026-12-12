// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)
#ifndef AUDIO_CONFIG_HPP
#define AUDIO_CONFIG_HPP

// The audio settings, read from the environment in one place (host-tested: tests/test_audio_config.cpp). main reads
// the mode and the browser mixer config at start-up. AudioAcks reads its own settings at each session start.

#include "nbt_env.hpp"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace nbt {

// Bluetooth audio mode (default ON since v1.7.5; car-verified 2026-10-23): leaves Android Auto media to the
// phone's Bluetooth A2DP link. The ServiceDiscovery omits the AA media sink (channel 9) so the phone plays
// media over A2DP, and the daemon asks the AudioManager for the car's Bluetooth audio
// source (`audioconn -b 0x3a 0x1`, car-verified to work from outside the HMI). The A2I pipeline is not
// opened in this mode. Overrides: NBT_BT_SRC (default 0x3a eSRC_A2DP), NBT_BT_SINK (default 0x1
// eSNK_SPEAKERS), NBT_BT_RELEASE=1 (release the source when the phone disconnects), NBT_SDR_DROP.
// Audio path for Android Auto sound. NBT_AUDIO_MODE picks it; when unset, the older NBT_AUDIO_BT switch decides
// (on = bt, 0/off = a2i) and with neither set the default is bt again (v1.8.66; browser was the default in
// v1.8.61..v1.8.65 and stays available with NBT_AUDIO_MODE=browser).
//   bt       (default) media, nav prompts and Assistant speech stay on the phone's Bluetooth A2DP link
//   browser  the AA media (ch 9), guidance (ch 8) and system-audio (ch 16) streams are mixed in the
//            daemon, with media ducked under guidance/system sounds, and played through the car's browser audio
//            source (A2I input_stereo_3, ConnectionMaster connection 0xb8). See browser_audio.hpp.
//   a2i      the old staged A2I pipeline (a2i_audio.cpp, NBT_AUDIO_STAGE); not audible on the car
enum AudioMode { AUDIO_MODE_BT = 0, AUDIO_MODE_BROWSER = 1, AUDIO_MODE_A2I = 2 };

// "Use Native Audio instead of Bluetooth" (iDrive Settings checkbox, rhmiapp-45; flag kNativeAudioFlagName, a
// hand-made one also counts, nbt_paths.hpp): browser mode, i.e. Android Auto sound over the Android Auto connection
// through the car's own audio instead of Bluetooth A2DP. Only when neither NBT_AUDIO_MODE nor NBT_AUDIO_BT is set in
// nbt-aad.env (those win). Read once per daemon run, so a change applies at the next Start / Restart.
static const char* const kNativeAudioFlagName = "native-audio";

// Pure part (host-tested): NBT_AUDIO_MODE's value (NULL = unset), envFlag("NBT_AUDIO_BT") (-1 = unset) and the flag file.
inline AudioMode audioModeSetting(const char* mode, int bt, bool nativeFlag) {
    if (mode && *mode) {
        if (strcmp(mode, "browser") == 0) return AUDIO_MODE_BROWSER;
        if (strcmp(mode, "a2i") == 0) return AUDIO_MODE_A2I;
        if (strcmp(mode, "bt") == 0) return AUDIO_MODE_BT;
    }
    if (bt >= 0) return bt == 0 ? AUDIO_MODE_A2I : AUDIO_MODE_BT;
    return nativeFlag ? AUDIO_MODE_BROWSER : AUDIO_MODE_BT;
}

// The checkbox is read once: every audioMode() caller in a run must see the same mode, even if the box is flipped.
inline bool nativeAudioFlagSet() {
    static int s = -1;
    if (s < 0) s = flagSet(kNativeAudioFlagName) ? 1 : 0;
    return s == 1;
}

inline AudioMode audioMode() {
    return audioModeSetting(getenv("NBT_AUDIO_MODE"), envFlag("NBT_AUDIO_BT"), nativeAudioFlagSet());
}

inline const char* audioModeName(AudioMode m) {
    return m == AUDIO_MODE_BROWSER ? "browser" : (m == AUDIO_MODE_A2I ? "a2i" : "bt");
}

inline bool btAudioEnabled() {
    return audioMode() == AUDIO_MODE_BT;
}

inline bool browserAudioEnabled() {
    return audioMode() == AUDIO_MODE_BROWSER;
}

const uint32_t kBrowserConnDefault = 0xb8;

// Browser audio mode (browser_audio.hpp has what each setting does).
struct BrowserConfig {
    uint32_t conn;              // NBT_BROWSER_CONN: connection id (0xb8; 0 = do not route)
    uint32_t want_rate;         // NBT_BROWSER_RATE: device rate to ask for (48000)
    uint32_t force_rate;        // NBT_BROWSER_FORCE_RATE: experiment, ask for this rate whatever (0 = off)
    int idle_s;                 // NBT_BROWSER_IDLE_S: release after this long without sound once media played (10)
    int prompt_idle_ms;         // NBT_BROWSER_PROMPT_IDLE_MS: release this long after a prompt alone (1000)
    uint32_t wait_ms;           // NBT_BROWSER_WAIT_MS: late-input wait per block (30, 0..60)
    uint32_t preroll_ms;        // NBT_BROWSER_PREROLL_MS: pre-roll per stream (60, 0..200)
    bool drift;                 // NBT_BROWSER_DRIFT: media clock-drift correction (on)
    bool drift_pi;              // NBT_BROWSER_DRIFT_LOOP: proportional-integral (default) or p
    int prio;                   // NBT_BROWSER_PRIO: mixer thread priority (15, 0..63; 0 = leave alone)
    bool resampler_linear;      // NBT_BROWSER_RESAMPLER=linear (default speexdsp)
    int speex_q;                // NBT_BROWSER_SPEEX_Q (5, 0..10)
    const char* resampler_file; // NBT_BROWSER_RESAMPLER_FILE: run-time engine switch (/tmp/nbt_resampler; "" = off)
    int duck_db;                // NBT_DUCK_DB: media level while ducked (-12)
    uint32_t duck_attack_ms;    // NBT_DUCK_ATTACK_MS (80)
    uint32_t duck_release_ms;   // NBT_DUCK_RELEASE_MS (500)
    uint32_t duck_hold_ms;      // NBT_DUCK_HOLD_MS (600)
    int media_gain_db;          // NBT_MEDIA_GAIN_DB (0)
    int guidance_gain_db;       // NBT_GUIDANCE_GAIN_DB (0)
    int system_gain_db;         // NBT_SYSTEM_GAIN_DB (0)
    bool defer_acks;            // NBT_AA_DEFER_ACKS: ack AA audio once played (on)
    bool underflow_reports;     // NBT_AA_UNDERFLOW_REPORT: AudioUnderflowNotification to the phone (on)
    bool backlog_trim;          // NBT_BROWSER_BACKLOG_TRIM: drop a media backlog a slow route build left (on)
    BrowserConfig();            // the defaults
};
BrowserConfig readBrowserConfig();

} // namespace nbt

#endif // AUDIO_CONFIG_HPP
