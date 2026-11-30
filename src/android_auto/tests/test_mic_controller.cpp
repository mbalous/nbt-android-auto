#include "../aa_mic.cpp"
#include <assert.h>
#include <atomic>
#include <stdlib.h>

static int removed(void* context) {
    return static_cast<std::atomic<int>*>(context)->load();
}
static void open_changed(bool open, void* context) {
    std::atomic<int>* state = static_cast<std::atomic<int>*>(context);
    state->store(open ? 1 : 0);
}
static bool wait_file(const char* path,bool present) {
    for (int i=0;i<400;++i) {
        if ((access(path,F_OK)==0)==present) return true;
        usleep(10000);
    }
    return false;
}
static bool wait_bytes(nbt::AASession& session,size_t old) {
    for (int i=0;i<400;++i) { if (session.bytes()>old) return true; usleep(10000); }
    return false;
}
static bool wait_state(nbt::MicCapture& mic, bool open, bool failed) {
    for (int i=0;i<400;++i) {
        if (mic.isOpen()==open && mic.hasFailed()==failed) return true;
        usleep(10000);
    }
    return false;
}

int main(int argc,char** argv) {
    assert(argc==4 && chdir(argv[3])==0);
    signal(SIGPIPE,SIG_IGN);
    assert(setenv("NBT_MIC_TEST_LIBRARY",argv[2],1)==0);
    assert(setenv("TEST_MIC_MARKER","a2i-opened",1)==0);
    assert(setenv("TEST_MIC_BLOCKED","a2i-blocked",1)==0);
    assert(setenv("TEST_MIC_MODE","normal",1)==0);
    nbt::AASession session;
    std::atomic<int> gone(0);
    std::atomic<int> open_state(0);
    nbt::MicCapture mic;
    assert(mic.start(session,removed,&gone));
    mic.setOpenCallback(open_changed,&open_state);
    usleep(100000);
    assert(access("a2i-opened",F_OK)!=0 && session.bytes()==0);
    session.request(true);
    usleep(100000);
    assert(access("a2i-opened",F_OK)!=0 && session.bytes()==0);
    mic.arm();
    assert(wait_bytes(session,0) && wait_state(mic,true,false));
    assert(open_state.load()==1);
    session.request(false);
    assert(wait_state(mic,false,false));
    assert(open_state.load()==0);
    const size_t after_close=session.bytes();
    usleep(100000);
    assert(session.bytes()==after_close);
    session.request(true);
    assert(wait_bytes(session,after_close) && wait_state(mic,true,false));
    session.request(false);
    session.request(true);
    const size_t after_reopen=session.bytes();
    assert(wait_bytes(session,after_reopen) && wait_state(mic,true,false));
    gone.store(1);
    assert(wait_state(mic,false,false));
    assert(open_state.load()==0);
    const size_t after_disconnect=session.bytes();
    usleep(100000);
    assert(session.bytes()==after_disconnect);
    session.request(false);session.request(true);
    usleep(100000);
    assert(session.bytes()==after_disconnect);
    mic.stop();
    assert(!mic.isOpen() && !mic.hasFailed());
    session.disconnect();

    unlink("a2i-opened");
    gone.store(0);
    assert(setenv("TEST_MIC_MODE","open-fail",1)==0);
    nbt::AASession failedSession;
    nbt::MicCapture failed;
    assert(failed.start(failedSession,removed,&gone));
    failed.arm();failedSession.request(true);
    assert(wait_state(failed,false,true));
    assert(failedSession.bytes()==0);
    failedSession.request(false);
    assert(wait_state(failed,false,false));
    failed.stop();
    failedSession.disconnect();

    unlink("a2i-opened");
    assert(setenv("TEST_MIC_MODE","start-fail",1)==0);
    nbt::AASession startFailedSession;
    nbt::MicCapture startFailed;
    assert(startFailed.start(startFailedSession,removed,&gone));
    startFailed.arm();startFailedSession.request(true);
    assert(wait_state(startFailed,false,true));
    assert(startFailedSession.bytes()==0);
    startFailedSession.request(false);
    startFailed.stop();
    startFailedSession.disconnect();

    unlink("a2i-opened");
    assert(setenv("TEST_MIC_MODE","notify-fail",1)==0);
    nbt::AASession notifyFailedSession;
    nbt::MicCapture notifyFailed;
    assert(notifyFailed.start(notifyFailedSession,removed,&gone));
    notifyFailed.arm();notifyFailedSession.request(true);
    assert(wait_state(notifyFailed,false,true));
    assert(notifyFailedSession.bytes()==0);
    notifyFailed.stop();
    notifyFailedSession.disconnect();

    unlink("a2i-opened");
    assert(setenv("TEST_MIC_MODE","normal",1)==0);
    nbt::AASession disconnectedSession;
    nbt::MicCapture disconnected;
    assert(disconnected.start(disconnectedSession,removed,&gone));
    disconnected.arm();disconnectedSession.request(true);
    assert(wait_bytes(disconnectedSession,0) && wait_state(disconnected,true,false));
    disconnectedSession.disconnect();
    assert(wait_state(disconnected,false,false));
    const size_t after_session_end=disconnectedSession.bytes();
    usleep(100000);
    assert(disconnectedSession.bytes()==after_session_end);
    disconnected.stop();

    unlink("a2i-opened");
    assert(setenv("TEST_MIC_MODE","blocked",1)==0);
    nbt::AASession blockedSession;
    nbt::MicCapture blocked;
    assert(blocked.start(blockedSession,removed,&gone));
    blocked.arm();blockedSession.request(true);
    assert(wait_file("a2i-blocked",true));
    const long long before=monotonicMs();
    blocked.stop();
    const long long elapsed=monotonicMs()-before;
    assert(elapsed>=0 && elapsed<2500);
    assert(blockedSession.bytes()==0);
    assert(!blocked.isOpen() && !blocked.hasFailed());
    blockedSession.request(false);blockedSession.request(true);
    usleep(100000);
    assert(blockedSession.bytes()==0);
    blockedSession.disconnect();
    return 0;
}
