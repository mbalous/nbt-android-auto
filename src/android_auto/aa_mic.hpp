#ifndef NBT_AA_MIC_HPP
#define NBT_AA_MIC_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

namespace nbt {
class AASession;

class MicCapture {
public:
    typedef int (*StopRequested)(void*);
    typedef void (*OpenCallback)(bool, void*);
    MicCapture();
    ~MicCapture();
    bool start(AASession& session, StopRequested removed, void* context);
    // Set before arm(); the callback must not call back into MicCapture.
    void setOpenCallback(OpenCallback cb, void* context);
    void arm();
    bool isOpen();
    bool hasFailed();
    // The session must be stopped before this object is destroyed.
    void stop();
private:
    MicCapture(const MicCapture&);
    MicCapture& operator=(const MicCapture&);
    static void request(bool on, void* user);
    static void* threadEntry(void* user);
    void run();
    void closePipes();
    void markFailure(const char* reason);
    pthread_mutex_t mutex_;
    pthread_t thread_;
    AASession* session_;
    StopRequested removed_;
    void* context_;
    OpenCallback openCallback_;
    void* openContext_;
    bool threadOn_, armed_, quit_, disconnected_, wanted_, failed_;
    unsigned generation_, childGeneration_;
    pid_t pid_;
    int control_, pcm_;
    long long closeAt_, startAt_;
    bool killed_, opened_;
    uint8_t bytes_[512];
    size_t used_;
};
}
#endif
