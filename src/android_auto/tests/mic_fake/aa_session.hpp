#ifndef TEST_MIC_AA_SESSION_HPP
#define TEST_MIC_AA_SESSION_HPP
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

namespace nbt {
class AASession {
public:
    typedef void (*Callback)(bool,void*);
    AASession(): callback_(0), user_(0), active_(true), mic_(false), bytes_(0) { pthread_mutex_init(&mx_,0); }
    ~AASession() { pthread_mutex_destroy(&mx_); }
    void setMicRequestCallback(Callback cb, void* user) { callback_=cb;user_=user; }
    bool isActive() const { pthread_mutex_lock(&mx_); bool b=active_;pthread_mutex_unlock(&mx_);return b; }
    void postMicData(const uint8_t*,size_t len) {
        pthread_mutex_lock(&mx_);
        if (mic_) bytes_+=len;
        pthread_mutex_unlock(&mx_);
    }
    void request(bool on) {
        pthread_mutex_lock(&mx_);mic_=on;pthread_mutex_unlock(&mx_);
        callback_(on,user_);
    }
    size_t bytes() const { pthread_mutex_lock(&mx_);size_t n=bytes_;pthread_mutex_unlock(&mx_);return n; }
    void disconnect() { pthread_mutex_lock(&mx_);active_=false;pthread_mutex_unlock(&mx_); }
private:
    mutable pthread_mutex_t mx_;
    Callback callback_;
    void* user_;
    bool active_,mic_;
    size_t bytes_;
};
}
#endif
