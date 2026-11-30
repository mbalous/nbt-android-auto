#define NBT_AA_VOICE_FILE "mic-voice-marker"
#include "../aa_media_out.cpp"
#include "../aa_mic.cpp"
#include <assert.h>
#include <stdlib.h>

static void mic_open(bool open, void*) {
    nbt::mediaout::onMicOpen(open);
}

static bool wait_open(nbt::MicCapture& mic, bool open) {
    for (int i = 0; i < 400; ++i) {
        if (mic.isOpen() == open) return true;
        usleep(10000);
    }
    return false;
}

static bool voice_requested() {
    pthread_mutex_lock(&nbt::mediaout::g_mx);
    const bool requested = nbt::mediaout::g_voice.requested();
    pthread_mutex_unlock(&nbt::mediaout::g_mx);
    return requested;
}

int main(int argc, char** argv) {
    assert(argc == 4 && chdir(argv[3]) == 0);
    signal(SIGPIPE, SIG_IGN);
    assert(setenv("NBT_MIC_TEST_LIBRARY", argv[2], 1) == 0);
    assert(setenv("TEST_MIC_MODE", "normal", 1) == 0);
    assert(setenv("TEST_MIC_MARKER", "mic-voice-opened", 1) == 0);
    nbt::AASession session;
    nbt::MicCapture mic;
    nbt::mediaout::g_voiceEnabled = true;
    assert(mic.start(session, 0, 0));
    mic.setOpenCallback(mic_open, 0);
    mic.arm();
    assert(!voice_requested());
    session.request(true);
    assert(wait_open(mic, true));
    assert(voice_requested() && access(NBT_AA_VOICE_FILE, F_OK) == 0);
    nbt::mediaout::onVoice(true);
    session.request(false);
    assert(wait_open(mic, false));
    assert(voice_requested());
    nbt::mediaout::onVoice(false);
    assert(!voice_requested());
    session.request(true);
    assert(wait_open(mic, true) && voice_requested());
    session.disconnect();
    assert(wait_open(mic, false) && !voice_requested());
    mic.stop();
    nbt::removeVoiceMarker();
    assert(unlink("mic-voice-opened") == 0);
    return 0;
}
