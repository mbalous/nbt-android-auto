#ifndef NBT_VOICE_SESSION_HPP
#define NBT_VOICE_SESSION_HPP

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef NBT_AA_VOICE_FILE
#define NBT_AA_VOICE_FILE "/fs/ram3/nbt-aa-native/voice-session"
#endif

namespace nbt {

class VoiceWindow {
public:
    VoiceWindow() : active_(false), requested_(false), stopped_(0), last_audio_(0) {}
    void request(bool on, long long now) {
        requested_ = on;
        if (on) { active_ = true; stopped_ = 0; last_audio_ = now; }
        else if (active_) stopped_ = now;
    }
    void audio(long long now) { if (active_) last_audio_ = now; }
    bool active(long long now, bool queued = false) {
        if (active_ && !requested_ &&
            (now - stopped_ >= 2500 || (!queued && now - stopped_ >= 400 && now - last_audio_ >= 400)))
            active_ = false;
        return active_;
    }
    bool requested() const { return requested_; }
    void clear() { active_ = requested_ = false; }
private:
    bool active_, requested_;
    long long stopped_, last_audio_;
};

inline bool writeVoiceMarker() {
    FILE* f = fopen(NBT_AA_VOICE_FILE ".tmp", "w");
    if (!f) { perror("AA_VOICE marker open"); return false; }
    const bool written = fprintf(f, "%ld\n", (long)getpid()) > 0;
    const bool closed = fclose(f) == 0;
    if (!written || !closed || rename(NBT_AA_VOICE_FILE ".tmp", NBT_AA_VOICE_FILE)) {
        fprintf(stderr, "AA_VOICE marker write failed\n");
        if (unlink(NBT_AA_VOICE_FILE ".tmp") && errno != ENOENT) perror("AA_VOICE marker cleanup");
        return false;
    }
    return true;
}

inline bool voiceMarkerLive() {
    FILE* f = fopen(NBT_AA_VOICE_FILE, "r");
    if (!f) return false;
    long id = 0;
    char extra;
    const bool valid = fscanf(f, "%ld %c", &id, &extra) == 1 && id > 1 && id <= INT_MAX &&
                       (long)(pid_t)id == id;
    fclose(f);
    if (!valid) return false;
    return kill((pid_t)id, 0) == 0 || errno == EPERM;
}

inline void removeVoiceMarker() {
    if (unlink(NBT_AA_VOICE_FILE) && errno != ENOENT) perror("AA_VOICE marker remove");
}

}
#endif
