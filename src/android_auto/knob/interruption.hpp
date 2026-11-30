#ifndef NBT_INTERRUPTION_HPP
#define NBT_INTERRUPTION_HPP

#include <stdint.h>

namespace nbt {

class Interruption {
public:
    enum Action { None, Pause, Resume };

    Interruption() { reset(); }
    void reset() {
        call_ = voice_ = muted_ = attempted_ = pending_ = owned_ = false;
        source_ = -1;
        gone_ = -1;
        voiceAt_ = sentAt_ = 0;
        session_ = currentSession_ = 0;
        sourceGeneration_ = ownedGeneration_ = 0;
    }

    void shortVoice(long long now, int auxState) {
        if (voice_) return;
        voice_ = true;
        muted_ = auxState == 4;
        voiceAt_ = now;
    }

    void source(int source, int auxState, bool call, bool other, long long now) {
        if (source != source_) ++sourceGeneration_;
        source_ = source;
        if (call) {
            call_ = true;
            gone_ = -1;
        } else if (call_) {
            if (other) gone_ = -1;
            else if (gone_ < 0) gone_ = now;
        }
        if (voice_) {
            if (auxState == 4) muted_ = true;
            else if (auxState < 0 || (auxState == 0 && muted_)) voice_ = false;
        }
    }

    void userAction() {
        if (call_ || voice_ || pending_ || owned_) attempted_ = true;
        pending_ = owned_ = false;
    }

    bool active() const { return call_ || voice_; }
    bool holding() const { return active() || pending_ || owned_; }

    Action poll(long long now, uint64_t session, int auxSource, int mediaState, bool assistant) {
        if (now < 0) { reset(); return None; }
        if (!session) {
            pending_ = owned_ = false;
            attempted_ = active();
            currentSession_ = 0;
            return None;
        }
        if (currentSession_ && currentSession_ != session) {
            pending_ = owned_ = false;
            attempted_ = active();
        }
        currentSession_ = session;
        if (call_ && gone_ >= 0 && now - gone_ >= 2000) { call_ = false; gone_ = -1; }
        if (voice_ && !muted_ && now - voiceAt_ >= 4000) voice_ = false;

        if ((pending_ || owned_) &&
            (session != session_ || source_ != auxSource || sourceGeneration_ != ownedGeneration_)) {
            pending_ = owned_ = false;
            attempted_ = true;
        }
        if (pending_) {
            if (now - sentAt_ >= 1500) pending_ = false;
            else if (mediaState == 3) { pending_ = false; owned_ = true; }
            else if (mediaState != 2) pending_ = false;
        }
        if (owned_ && mediaState != 3) owned_ = false;
        if (active()) {
            if (!attempted_) {
                attempted_ = true;
                if (!assistant && source_ == auxSource && mediaState == 2) {
                    pending_ = true;
                    sentAt_ = now;
                    session_ = session;
                    ownedGeneration_ = sourceGeneration_;
                    return Pause;
                }
            }
        } else if (!assistant && owned_) {
            owned_ = false;
            attempted_ = false;
            return Resume;
        }
        if (!active() && !pending_ && !owned_ && !assistant) attempted_ = false;
        return None;
    }

    void pauseSent(bool sent) {
        if (!sent) pending_ = false;
    }

private:
    bool call_, voice_, muted_, attempted_, pending_, owned_;
    int source_;
    long long gone_, voiceAt_, sentAt_;
    uint64_t session_, currentSession_;
    unsigned sourceGeneration_, ownedGeneration_;
};

} // namespace nbt
#endif
