#include "aa_mic.hpp"
#include "aa_session.hpp"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__QNXNTO__) && defined(NBT_OPEN_TOOLCHAIN)
#include "../idrive/qnx_spawn_compat.h"
#else
#include <spawn.h>
#endif

#ifndef NBT_MIC_WORKER
#define NBT_MIC_WORKER "/var/opt/hmi/data/rw/NbtAndroidAutoRT/nbt_mic_worker"
#endif
#ifndef NBT_MIC_OPEN_FILE
#define NBT_MIC_OPEN_FILE "/fs/ram3/nbt-aa-mic"
#define NBT_MIC_FAILED_FILE "/fs/ram3/nbt-aa-native/mic.failed"
#endif

extern char** environ;
namespace {
long long monotonicMs() {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return -1;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
void closeFd(int& fd) {
    if (fd>=0) {
        if (close(fd)) fprintf(stderr,"AA_MIC close fd failed: %d\n",errno);
        fd=-1;
    }
}
void removeMarker(const char* path) {
    if (unlink(path) && errno!=ENOENT) fprintf(stderr,"AA_MIC remove %s failed: %d\n",path,errno);
}
bool marker(const char* path, const char* text) {
    int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0600);
    if (fd<0) { fprintf(stderr,"AA_MIC create %s failed: %d\n",path,errno); return false; }
    const size_t size=strlen(text);
    const bool ok=write(fd,text,size)==(ssize_t)size;
    const bool closed=close(fd)==0;
    if (!ok || !closed) fprintf(stderr,"AA_MIC write %s failed: %d\n",path,errno);
    return ok && closed;
}
bool safePipe(int fds[2]) {
    if (pipe(fds)) return false;
    for (int i=0;i<2;++i) {
        if (fds[i]<4) {
            int higher=fcntl(fds[i],F_DUPFD,4);
            if (higher<0) { closeFd(fds[0]);closeFd(fds[1]);return false; }
            closeFd(fds[i]);fds[i]=higher;
        }
        int flags=fcntl(fds[i],F_GETFD);
        if (flags<0 || fcntl(fds[i],F_SETFD,flags|FD_CLOEXEC)<0) {
            closeFd(fds[0]);closeFd(fds[1]);return false;
        }
    }
    return true;
}

pid_t launch(int control, int pcm) {
    char name[]=NBT_MIC_WORKER;
    char* args[]={name,0};
#ifdef __QNXNTO__
    int map[]={control,1,2,pcm};
    return spawn(name,4,map,0,args,environ);
#else
    posix_spawn_file_actions_t actions;
    int rc=posix_spawn_file_actions_init(&actions);
    if (rc) { errno=rc; return -1; }
    rc=posix_spawn_file_actions_adddup2(&actions,control,0);
    if (!rc) rc=posix_spawn_file_actions_adddup2(&actions,pcm,3);
    pid_t pid=-1;
    if (!rc) rc=posix_spawn(&pid,name,&actions,0,args,environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc) { errno=rc; return -1; }
    return pid;
#endif
}
}

namespace nbt {
MicCapture::MicCapture()
    : session_(0), removed_(0), context_(0), threadOn_(false), armed_(false), quit_(false), disconnected_(false),
      wanted_(false), failed_(false), generation_(0), childGeneration_(0), pid_(0), control_(-1), pcm_(-1),
      closeAt_(-1), startAt_(-1), killed_(false), opened_(false), used_(0) {
    pthread_mutex_init(&mutex_,0);
}
MicCapture::~MicCapture() {
    stop();
    pthread_mutex_destroy(&mutex_);
}
bool MicCapture::start(AASession& session, StopRequested removed, void* context) {
    removeMarker(NBT_MIC_OPEN_FILE);
    removeMarker(NBT_MIC_FAILED_FILE);
    session_=&session;removed_=removed;context_=context;
    const int rc=pthread_create(&thread_,0,threadEntry,this);
    if (rc) { fprintf(stderr,"AA_MIC controller thread failed rc=%d\n",rc);return false; }
    threadOn_=true;
    session.setMicRequestCallback(request,this);
    return true;
}
void MicCapture::arm() {
    pthread_mutex_lock(&mutex_);
    armed_=true;
    pthread_mutex_unlock(&mutex_);
}
void MicCapture::closePipes() {
    closeFd(control_);
    closeFd(pcm_);
    used_=0;
    opened_=false;
    removeMarker(NBT_MIC_OPEN_FILE);
    if (pid_ && closeAt_<0) closeAt_=monotonicMs();
}
void MicCapture::markFailure(const char* reason) {
    fprintf(stderr,"AA_MIC %s\n",reason);
    failed_=true;
    marker(NBT_MIC_FAILED_FILE,reason);
}
void MicCapture::request(bool on, void* user) {
    MicCapture* m=static_cast<MicCapture*>(user);
    pthread_mutex_lock(&m->mutex_);
    if (!m->quit_ && !m->disconnected_ && on!=m->wanted_) {
        m->wanted_=on;
        ++m->generation_;
        m->failed_=false;
        removeMarker(NBT_MIC_FAILED_FILE);
        if (!on) m->closePipes();
    }
    pthread_mutex_unlock(&m->mutex_);
}
void* MicCapture::threadEntry(void* user) {
    static_cast<MicCapture*>(user)->run();
    return 0;
}
void MicCapture::run() {
    for (;;) {
        const bool removed=removed_ && removed_(context_);
        const long long now=monotonicMs();
        pthread_mutex_lock(&mutex_);
        if (now<0 || removed || (armed_ && !session_->isActive())) {
            if (!disconnected_) fprintf(stderr,"AA_MIC stopping on disconnect or clock failure\n");
            disconnected_=true;wanted_=false;closePipes();
        }
        if (quit_) closePipes();
        if (pid_) {
            int status=0;
            pid_t result=waitpid(pid_,&status,WNOHANG);
            if (result==pid_ || (result<0 && errno==ECHILD)) {
                const bool unexpected=control_>=0 && wanted_ && !quit_ && childGeneration_==generation_;
                closePipes();
                pid_=0;closeAt_=-1;killed_=false;
                if (unexpected) markFailure("capture worker exited");
            } else if (result<0 && errno!=EINTR) {
                markFailure("cannot reap capture worker");
                closePipes();
            } else if (control_<0 && (now<0 || closeAt_<0 || now-closeAt_>=500) && !killed_) {
                if (kill(pid_,SIGKILL) && errno!=ESRCH) fprintf(stderr,"AA_MIC worker kill failed: %d\n",errno);
                killed_=true;
            }
        }
        if (quit_ && (!pid_ || (killed_ && (now<0 || closeAt_<0 || now-closeAt_>=1500)))) {
            if (pid_) fprintf(stderr,"AA_MIC worker did not reap after SIGKILL\n");
            pthread_mutex_unlock(&mutex_);
            break;
        }
        if (pid_ && control_>=0 && pcm_>=0) {
            for (int i=0;i<8;++i) {
                ssize_t n=read(pcm_,bytes_+used_,sizeof(bytes_)-used_);
                if (n>0) {
                    used_+=(size_t)n;
                    if (used_==sizeof(bytes_)) {
                        if (!opened_) {
                            opened_=marker(NBT_MIC_OPEN_FILE,"open\n");
                            if (!opened_) { markFailure("cannot record microphone open state");closePipes();break; }
                        }
                        session_->postMicData(bytes_,sizeof(bytes_));
                        used_=0;
                    }
                } else if (!n) {
                    markFailure("capture worker closed PCM pipe");
                    closePipes();break;
                } else if (errno==EINTR) continue;
                else if (errno==EAGAIN || errno==EWOULDBLOCK) break;
                else { markFailure("capture pipe read failed");closePipes();break; }
            }
            if (!opened_ && startAt_>=0 && now-startAt_>=5000) {
                markFailure("capture worker did not produce audio");closePipes();
            }
        }
        const bool launchNow=armed_ && wanted_ && !failed_ && !quit_ && !disconnected_ && !pid_;
        const unsigned generation=generation_;
        pthread_mutex_unlock(&mutex_);
        if (launchNow) {
            int control[2]={-1,-1}, audio[2]={-1,-1};
            pid_t child=-1;
            if (safePipe(control) && safePipe(audio)) {
                const int flags=fcntl(audio[0],F_GETFL);
                if (flags>=0 && fcntl(audio[0],F_SETFL,flags|O_NONBLOCK)>=0)
                    child=launch(control[0],audio[1]);
            }
            closeFd(control[0]);closeFd(audio[1]);
            pthread_mutex_lock(&mutex_);
            if (child<0) {
                closeFd(control[1]);closeFd(audio[0]);
                if (wanted_ && generation==generation_ && !quit_) markFailure("cannot start capture worker");
            } else {
                pid_=child;control_=control[1];pcm_=audio[0];childGeneration_=generation;
                closeAt_=-1;startAt_=monotonicMs();killed_=false;
                if (quit_ || disconnected_ || !wanted_ || generation!=generation_ || startAt_<0) closePipes();
                else if (write(control_,"S",1)!=1) {
                    markFailure("cannot start capture worker over lifetime pipe");closePipes();
                }
            }
            pthread_mutex_unlock(&mutex_);
        }
        usleep(20000);
    }
}
void MicCapture::stop() {
    if (!threadOn_) return;
    pthread_mutex_lock(&mutex_);
    quit_=true;wanted_=false;closePipes();
    pthread_mutex_unlock(&mutex_);
    pthread_join(thread_,0);
    threadOn_=false;
    removeMarker(NBT_MIC_OPEN_FILE);
    removeMarker(NBT_MIC_FAILED_FILE);
}
}
