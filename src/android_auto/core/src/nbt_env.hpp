// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)
#ifndef NBT_ENV_HPP
#define NBT_ENV_HPP

#include <stdlib.h>
#include <string.h>

#include "nbt_paths.hpp"

namespace nbt {

// Unset, empty or unrecognized values leave the decision to the caller.
inline int envFlag(const char* name) {
    const char* e = name ? getenv(name) : NULL;
    if (!e || !*e) return -1;
    if (strcmp(e, "0") == 0 || strcmp(e, "off") == 0 || strcmp(e, "no") == 0 ||
        strcmp(e, "false") == 0) return 0;
    if (strcmp(e, "1") == 0 || strcmp(e, "on") == 0 || strcmp(e, "yes") == 0 ||
        strcmp(e, "true") == 0) return 1;
    return -1;
}

inline bool logVerbose() {
    static int v = -1;
    if (v < 0) v = envFlag("NBT_VERBOSE") > 0 ? 1 : 0;
    return v == 1;
}

// NBT_VID_RES: 1 = 800x480, 2 = 1280x720 (default), 3 = 1920x1080.
inline int videoResolution() {
    const char* e = getenv("NBT_VID_RES");
    if (e && strcmp(e, "1") == 0) return 1;
    if (e && strcmp(e, "3") == 0) return 3;
    return 2;
}
inline int videoCanvasWidth() { return videoResolution() == 1 ? 800 : videoResolution() == 3 ? 1920 : 1280; }
inline int videoCanvasHeight() { return videoResolution() == 1 ? 480 : videoResolution() == 3 ? 1080 : 720; }

// NBT_VID_FPS: "30" or "60"; anything else = 0 (not set). On the wire VideoConfig.fps is 1 = 60 fps and
// 2 = 30 fps. When unset, the phone is asked for 30 fps while the decoder is declared at 60 fps.
inline unsigned videoFpsSetting() {
    const char* e = getenv("NBT_VID_FPS");
    if (e && strcmp(e, "30") == 0) return 30u;
    if (e && strcmp(e, "60") == 0) return 60u;
    return 0u;
}
inline unsigned videoRequestedFps() { return videoFpsSetting() ? videoFpsSetting() : 30u; }
inline unsigned videoDecoderFps() { return videoFpsSetting() ? videoFpsSetting() : 60u; }

inline bool flagSettingOn(const char* env, bool flagFile) {
    if (env && *env)
        return strcmp(env, "1") == 0 || strcmp(env, "on") == 0 || strcmp(env, "yes") == 0 || strcmp(env, "true") == 0;
    return flagFile;
}

// In Bluetooth mode, this keeps channel 8 advertised as a guidance sink.
inline bool speechBtEnabled() { return flagSettingOn(getenv("NBT_SPEECH_BT"), flagSet("speech-bt")); }

// Omit car position sensors from discovery so the phone uses its own.
inline bool phoneGpsEnabled() { return flagSettingOn(getenv("NBT_PHONE_GPS"), flagSet("phone-gps")); }

inline unsigned long envHex(const char* name, unsigned long def) {
    const char* e = getenv(name);
    if (!e || !*e) return def;
    char* end = NULL;
    unsigned long v = strtoul(e, &end, 0);
    return (end && end != e) ? v : def;
}

// A whole number setting clamped to [lo, hi]; unset or unparsable returns def.
inline long envRange(const char* name, long def, long lo, long hi) {
    const char* e = getenv(name);
    long v = def;
    if (e && *e) {
        char* end = NULL;
        long x = strtol(e, &end, 0);
        if (end && end != e) v = x;
    }
    return v < lo ? lo : (v > hi ? hi : v);
}

} // namespace nbt

#endif // NBT_ENV_HPP
