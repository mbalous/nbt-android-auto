#ifndef TEST_AA_SESSION_HPP
#define TEST_AA_SESSION_HPP

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <vector>

namespace nbt {

// Host capture tests feed the media callbacks directly; the session must not run.
class AASession {
public:
    enum EndReason {
        kEndUnknown, kEndCancelled, kEndTransport, kEndTimeout,
        kEndProtocol, kEndVersionRefused, kEndTls, kEndPeerVerification, kEndClockInvalid, kEndPeerExit
    };
    AASession() : token(0) { pthread_mutex_init(&mutex, 0); }
    ~AASession() { pthread_mutex_destroy(&mutex); }
    uint64_t token;
    pthread_mutex_t mutex;
    std::vector<uint64_t> consumed;
    std::vector<bool> videoFocus;
    void setVideoAckGate(bool) { abort(); }
    void setSetupTimeoutMs(uint32_t) { abort(); }
    uint64_t currentVideoToken() const { return token; }
    void postVideoConsumed(uint64_t value) {
        pthread_mutex_lock(&mutex);
        consumed.push_back(value);
        pthread_mutex_unlock(&mutex);
    }
    void setVideoFrameCallback(void (*)(uint32_t, std::vector<uint8_t>&, size_t, size_t, uint64_t, void*), void*) { abort(); }
    void setCodecConfigCallback(void (*)(const uint8_t*, size_t, void*), void*) { abort(); }
    void setReadyCallback(void (*)(uint64_t, void*), void*) { abort(); }
    enum SetupStage { kSetupVersion = 1, kSetupTls, kSetupDiscovery };
    void setSetupStageCallback(void (*)(SetupStage, void*), void*) { abort(); }
    void setNavStatusCallback(void (*)(uint16_t, const uint8_t*, size_t, void*), void*) { abort(); }
    void setMediaStatusCallback(void (*)(uint16_t, const uint8_t*, size_t, void*), void*) { abort(); }
    void setPhoneCallCallback(void (*)(bool, void*), void*) { abort(); }
    void setVideoFocusCallback(void (*)(bool, uint32_t, void*), void*) { abort(); }
    void setAudioFrameCallback(void (*)(uint8_t, const uint8_t*, size_t, uint64_t, void*), void*) { abort(); }
    void setAudioStateCallback(void (*)(uint8_t, bool, uint32_t, uint32_t, void*), void*) { abort(); }
    void setDeferredAudioAcks(bool) { abort(); }
    bool start(int) { abort(); }
    void stop() { abort(); }
    bool isActive() const { abort(); }
    EndReason endReason() const { abort(); }
    bool byeAndWait(uint32_t) { abort(); }
    void postVideoFocus(bool projected) { videoFocus.push_back(projected); }
    void postAudioConsumed(uint8_t, size_t) { abort(); }
    void postNightMode(bool) { abort(); }
    void postRelativeEvent(unsigned, int) { abort(); }
    void postKeyEvent(unsigned, bool) { abort(); }
};

} // namespace nbt

#endif
