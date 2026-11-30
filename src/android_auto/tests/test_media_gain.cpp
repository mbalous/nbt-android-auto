// Test the real f6 mixer without an A2I device.
#include "../aa_media_out.cpp"

using namespace nbt::mediaout;

static void check(bool ok, const char* message) {
    if (!ok) { fprintf(stderr, "%s\n", message); exit(1); }
}

static int sample(int percent) {
    setVolume(percent);
    g_s[S_MEDIA].put(10000, -10000);
    int16_t out[2] = {0, 0};
    mixMain(out, 1);
    check(out[0] == -out[1], "stereo gain differs");
    return out[0];
}

int main() {
    unsetenv("NBT_AA_VOLUME");
    for (int i = 0; i < S_N; ++i) g_s[i].init("test", 48000, 2, 1, 100, 10);
    check(sample(100) == 10000, "100% must not amplify");
    const int half = sample(50);
    check(half > 900 && half < 1100, "50% must use the shared dB curve");
    check(sample(0) == 0 && sample(-1) == 0, "zero and negative volume must be silent");
    check(sample(101) == 10000, "volume above 100 must be clamped");
    setenv("NBT_AA_VOLUME", "0", 1);
    check(sample(0) == 10000, "disabled software volume must preserve gain");

    nbt::VoiceWindow voice;
    voice.request(true, 1000);
    check(voice.active(5000), "voice remains active until STOP");
    voice.request(false, 5000);
    voice.audio(5200);
    check(voice.active(5599), "late voice audio extends the tail");
    check(!voice.active(5600), "quiet voice tail ends");
    voice.request(true, 6000);
    voice.request(false, 6100);
    check(voice.active(8599, true), "queued voice may finish within the bound");
    check(!voice.active(8600, true), "voice tail is bounded even with queued audio");
    voice.clear();
    voice.microphone(true, 9000);
    voice.request(true, 9100);
    voice.request(false, 9200);
    check(voice.active(15000), "open microphone holds the voice window after STOP");
    voice.microphone(false, 15000);
    check(voice.active(15399), "microphone closure starts the voice tail");
    check(!voice.active(15400), "voice tail ends after microphone closure");
    voice.request(true, 16000);
    voice.microphone(true, 16100);
    voice.microphone(false, 16200);
    check(voice.active(20000), "voice request holds the window after microphone closure");
    voice.request(false, 20000);
    check(!voice.active(20400), "voice tail ends after final holder releases");

    g_voice.request(true, 1000);
    g_voiceRouted = g_elsewhere = true;
    g_ready = false;
    g_s[S_MEDIA].put(1234, -1234);
    int16_t out[2] = {0, 0};
    mixMain(out, 1);
    check(out[0] == 0 && out[1] == 0 && g_s[S_MEDIA].count == 1, "voice media waits for b8");
    mixPrompt(out, 1);
    check(out[0] == 0 && out[1] == 0 && g_s[S_MEDIA].count == 1, "unready b8 must not consume voice");
    g_ready = true;
    mixPrompt(out, 1);
    check(out[0] == 1234 && out[1] == -1234 && g_s[S_MEDIA].count == 0, "voice media plays once over b8");
    g_voiceRouted = g_elsewhere = false;
    check(sample(100) == 10000, "ordinary media remains on the main output");
    for (int i = 0; i < S_N; ++i) free(g_s[i].buf);
    return 0;
}
