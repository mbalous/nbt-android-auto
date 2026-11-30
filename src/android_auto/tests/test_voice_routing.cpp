#define NBT_AA_SOURCE_FILE "voice-source"
#define NBT_AA_PROMPT_REQ "voice-prompt"
#define NBT_AA_PROMPT_READY "voice-ready"
#define NBT_AA_VOICE_FILE "voice-marker"
#include "../aa_media_out.cpp"
#include <assert.h>

using namespace nbt::mediaout;

static void file(const char* name, const char* text) {
    FILE* f = fopen(name, "w");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}
static bool wait_file(const char* name, bool exists, int ms = 5000) {
    for (int i = 0; i < ms / 10; ++i) {
        if ((access(name, F_OK) == 0) == exists) return true;
        usleep(10000);
    }
    return false;
}
static bool wait_ready(bool ready) {
    for (int i = 0; i < 500; ++i) {
        pthread_mutex_lock(&g_mx);
        const bool current = g_ready;
        pthread_mutex_unlock(&g_mx);
        if (current == ready) return true;
        usleep(10000);
    }
    return false;
}
static int fake_open(void** h, const A2ICfg*) { *h = (void*)1; return 0; }
static int fake_close(void** h) { *h = 0; return 0; }
static int fake_notify(void*) { return 0; }
static int fake_getbuf(void*, void**, size_t*) { return kNoBuffer; }
static int fake_write(void*, const void*, size_t, uint32_t) { return 0; }

int main(int argc, char** argv) {
    assert(argc == 2 && chdir(argv[1]) == 0);
    for (int i = 0; i < S_N; ++i) g_s[i].init("test", 48000, 2, 1, 100, 10);
    a_open = fake_open; a_close = fake_close; a_notify = fake_notify;
    a_getbuf = fake_getbuf; a_write = fake_write; a_err = 0;
    snprintf(g_prompt.endpoint, sizeof(g_prompt.endpoint), "fake");
    g_running = true; g_stop = false; g_voiceEnabled = true;
    file(kSourceFile, "garbage\n");
    pthread_t writer;
    assert(pthread_create(&writer, 0, promptWriter, 0) == 0);

    onVoice(true);
    assert(wait_file(NBT_AA_VOICE_FILE, true));
    usleep(150000);
    assert(access(kPromptReq, F_OK) != 0); // unknown source never steals audio
    file(kSourceFile, "0001\n");
    assert(wait_file(kPromptReq, true));
    const int16_t pcm[] = {1234, -1234};
    onAudio(9, (const uint8_t*)pcm, sizeof(pcm));
    int16_t out[2] = {0, 0};
    mixMain(out, 1);
    assert(out[0] == 0 && out[1] == 0);
    file(kPromptReady, "");
    assert(wait_ready(true));
    mixPrompt(out, 1);
    assert(out[0] == 1234 && out[1] == -1234);

    file(kSourceFile, "00f6\n");
    assert(wait_file(kPromptReq, false));
    onAudio(9, (const uint8_t*)pcm, sizeof(pcm));
    mixMain(out, 1);
    assert(out[0] == 1234 && out[1] == -1234);
    onVoice(false);
    assert(wait_file(NBT_AA_VOICE_FILE, false));
    unlink(kPromptReady);

    file(kSourceFile, "0001\n");
    onVoice(true);
    assert(wait_file(kPromptReq, true));
    assert(wait_file(kPromptReq, false)); // no acknowledgement: bounded fallback
    usleep(1200000);
    assert(access(kPromptReq, F_OK) != 0); // do not retry during the same voice session
    onVoice(false);
    assert(wait_file(NBT_AA_VOICE_FILE, false));

    onMicOpen(true);
    assert(wait_file(NBT_AA_VOICE_FILE, true));
    assert(wait_file(kPromptReq, true));
    onVoice(true);
    onVoice(false);
    usleep(500000);
    assert(access(NBT_AA_VOICE_FILE, F_OK) == 0);
    onMicOpen(false);
    assert(wait_file(NBT_AA_VOICE_FILE, false));

    pthread_mutex_lock(&g_mx);
    g_stop = true;
    pthread_mutex_unlock(&g_mx);
    assert(pthread_join(writer, 0) == 0);
    g_running = false;
    const unsigned remaining = g_s[S_MEDIA].count;
    onAudio(9, (const uint8_t*)pcm, sizeof(pcm));
    assert(g_s[S_MEDIA].count == remaining);
    unlink(kSourceFile);
    for (int i = 0; i < S_N; ++i) free(g_s[i].buf);
    return 0;
}
