#define NBT_AA_STATE_FILE "state"
#define NBT_AA_MEDIA_FILE "media"
#define NBT_AA_SOURCE_FILE "source"
#define NBT_AA_PROMPT_REQ "prompt"
#define NBT_AA_PROMPT_READY "ready"
#define NBT_AA_HIDDEN_FILE "hidden"
#define NBT_AA_LEAVE_FILE "leave"
#define NBT_AA_TUI_KEY "tuikey"
#define NBT_AA_REKEY "rekey"
#define NBT_AA_SHOW "show"
#define NBT_AA_PDC_MENU "pdc-menu"
#define NBT_AA_PDC_MENU_ACK "pdc-menu-ack"
#define NBT_AA_PDC_MENU_ACK_TMP "pdc-menu-ack.tmp"
#define NBT_AA_PDC_STATUS "pdc"
#define NBT_AA_VOICE_FILE "voice"
#define main nbt_knob_main
#include "../nbt_knob.cpp"
#undef main

#include <assert.h>

static void write_file(const char* path, const char* text) {
    FILE* f = fopen(path, "w");
    assert(f);
    assert(fputs(text, f) >= 0);
    assert(fclose(f) == 0);
}

static void wait_for_child() {
    for (int i = 0; i < 500 && g_promptChild; ++i) {
        g_promptNext = 0;
        promptRouteIfNeeded();
        usleep(10000);
    }
    assert(!g_promptChild);
}

int main(int argc, char** argv) {
    assert(argc == 2 && chdir(argv[1]) == 0);
    assert(!nbt::voiceMarkerLive());
    assert(nbt::writeVoiceMarker() && nbt::voiceMarkerLive());
    nbt::removeVoiceMarker();
    assert(!nbt::voiceMarkerLive());
    write_file("voice", "0\n");
    assert(!nbt::voiceMarkerLive());
    write_file("voice", "42 extra\n");
    assert(!nbt::voiceMarkerLive());
    pid_t gone = fork();
    assert(gone >= 0);
    if (!gone) _exit(0);
    assert(waitpid(gone, 0, 0) == gone);
    char dead[32];
    snprintf(dead, sizeof(dead), "%ld\n", (long)gone);
    write_file("voice", dead);
    assert(!nbt::voiceMarkerLive());
    nbt::removeVoiceMarker();
    g_prevMedia = -1;
    assert(!mediaStartedPlaying(3, false));
    assert(!mediaStartedPlaying(2, true));
    assert(!mediaStartedPlaying(2, false));
    assert(!mediaStartedPlaying(3, false));
    assert(mediaStartedPlaying(2, false));
    bool radioPressed = false;
    assert(!radioPress(0, radioPressed));
    assert(radioPress(2, radioPressed));
    assert(!radioPress(2, radioPressed));
    assert(!radioPress(1, radioPressed));
    assert(!radioPress(0, radioPressed));
    assert(radioPress(1, radioPressed));

    int input[2];
    assert(pipe(input) == 0);
    g_fd = input[1];
    write_file("hidden", "");
    write_file("state", "state=stopped\n");
    nbt::car::CcsEvent ptt = {};
    ptt.kind = 1; ptt.keycode = nbt::AAK_SEARCH; ptt.what = "PTT"; ptt.down = 1;
    const unsigned sent = g_sent;
    onKnob(ptt, 0);
    ptt.down = 0;
    onKnob(ptt, 0);
    assert(g_sent == sent);
    write_file("state", "state=running\n");
    ptt.down = 1;
    onKnob(ptt, 0);
    ptt.down = 0;
    onKnob(ptt, 0);
    char keys[32] = {};
    const ssize_t size = read(input[0], keys, sizeof(keys) - 1);
    assert(size > 0 && !strcmp(keys, "K 84 1\nK 84 0\n"));
    uint8_t value = 0x7f;
    nbt::most::View wheel = {};
    wheel.fkt = 0xC30; wheel.data = &value; wheel.len = 1;
    onWheel(wheel, 0);
    value = 0x80;
    onWheel(wheel, 0);
    value = 0x7e;
    onWheel(wheel, 0);
    char wheel_keys[48] = {};
    const ssize_t wheel_size = read(input[0], wheel_keys, sizeof(wheel_keys) - 1);
    assert(wheel_size > 0 && !strcmp(wheel_keys, "K 88 1\nK 88 0\nK 87 1\nK 87 0\n"));
    nbt::car::CcsEvent nav = {};
    nav.kind = 1; nav.what = "NAV"; nav.down = 1;
    const unsigned before_nav = g_sent;
    onKnob(nav, 0);
    assert(g_sent == before_nav && access("leave", F_OK) == 0);
    assert(unlink("leave") == 0 && unlink("hidden") == 0);
    nav.keycode = nbt::AAK_BACK;
    onKnob(nav, 0);
    assert(g_sent == before_nav && access("leave", F_OK) == 0 && access("hidden", F_OK) == 0);
    assert(unlink("leave") == 0);
    assert(unlink("hidden") == 0);
    nbt::car::CcsEvent back = {};
    back.kind = 1; back.what = "BACK"; back.keycode = nbt::AAK_BACK; back.down = 1;
    onKnob(back, 0);
    back.down = 0;
    onKnob(back, 0);
    char back_keys[32] = {};
    const ssize_t back_size = read(input[0], back_keys, sizeof(back_keys) - 1);
    assert(back_size > 0 && !strcmp(back_keys, "K 4 1\nK 4 0\n"));
    nbt::car::CcsEvent menu = {};
    menu.kind = 1; menu.what = "MENU"; menu.down = 1;
    onKnob(menu, 0);
    assert(access("tuikey", F_OK) != 0 && access("hidden", F_OK) != 0 && !g_rekey);
    menu.down = 0;
    onKnob(menu, 0);
    g_ccsSrc=0x3002; g_ccsDst=0x2025; g_ccsCounter=41; g_counterKnown=true;
    menu.down = 1;
    onKnob(menu, 0);
    assert(access("tuikey", F_OK) == 0 && access("hidden", F_OK) == 0 && g_rekey == 1);
    menu.down = 0; menu.cancel = 1;
    onKnob(menu, 0);
    assert(access("tuikey", F_OK) != 0 && !g_rekey);
    assert(unlink("leave") == 0);
    assert(unlink("hidden") == 0);
    menu.down = 1; menu.cancel = 0;
    onKnob(menu, 0);
    assert(g_rekey && g_terminalKeys.menuHeld());
    nbt::car::CcsEvent intervening = {};
    intervening.kind = 2; intervening.what = "ROTARY"; intervening.delta = 1;
    onKnob(intervening, 0);
    assert(!g_rekey && !g_terminalKeys.menuHeld() && access("tuikey", F_OK) != 0);
    assert(access("leave", F_OK) == 0 && access("hidden", F_OK) == 0);
    assert(unlink("leave") == 0 && unlink("hidden") == 0);
    menu.down = 1;
    onKnob(menu, 0);
    assert(g_rekey && g_terminalKeys.menuHeld());
    terminalLink(nbt::most::kDetached, 0);
    assert(!g_rekey && !g_terminalKeys.menuHeld() && !g_counterKnown);
    assert(unlink("leave") == 0);
    g_ccsSrc=0x3002; g_ccsDst=0x2025; g_ccsCounter=41; g_counterKnown=true;
    uint8_t hard_key[] = {1, 0x1d, 42, 1, 0, 0, 1};
    nbt::most::View echo = {};
    echo.fblock=0xe5; echo.inst=1; echo.fkt=0xc20; echo.op=0xc;
    echo.src=0x3002; echo.dst=0x2025; echo.data=hard_key; echo.len=sizeof(hard_key);
    g_ownDevice=0x2032;
    // A real key with the same payload and counter as a synthetic key must not be discarded.
    assert(!filterController(echo, 0));
    assert(g_counterKnown && g_ccsCounter==42 && g_ccsSrc==0x3002);
    echo.src=g_ownDevice; hard_key[2]=42;
    assert(filterController(echo, 0));
    hard_key[2]=45;
    assert(filterController(echo, 0));
    assert(g_ccsSrc==0x3002 && g_ccsCounter==42);
    echo.src=0x3002;
    hard_key[2]=43; hard_key[3]=0;
    assert(!filterController(echo, 0));
    assert(g_ccsCounter==43);
    terminalLink(nbt::most::kDetached, 0);
    assert(!g_counterKnown && !g_ccsSrc && !g_ownDevice);
    assert(!parkingInactive());
    write_file("pdc", "{\"PDCStatus\":1}\n");
    assert(!parkingInactive());
    write_file("pdc", "{\"PDCStatus\":2}\n");
    assert(parkingInactive());
    assert(unlink("pdc")==0);
    nbt::car::CcsEvent rotary = {};
    rotary.kind=2; rotary.what="ROTARY"; rotary.keycode=nbt::AAK_ROTARY_CONTROLLER; rotary.delta=1;
    onKnob(rotary, 0);
    assert(access("leave", F_OK)==0);
    assert(unlink("leave")==0);

    char state[96];
    snprintf(state, sizeof(state), "state=running\nsession=1\npid=%ld\n", (long)getpid());
    write_file("state", state);
    write_file("media", "2\n");
    g_auxSource = 0xf6;
    g_auxPause = false;
    g_lastSource = -1;
    uint8_t table[] = {0, 0, 0, 0xf6, 0, 0, 0x93, 0};
    nbt::most::View source = {};
    source.fkt = 0xC03; source.data = table; source.len = sizeof(table);
    onSource(source, 0);
    const unsigned before_call = g_sent;
    interruptionIfNeeded();
    assert(g_sent == before_call); // 093 is not a verified call connection
    table[6] = 0x90;
    onSource(source, 0);
    g_interruptNext = 0;
    interruptionIfNeeded();
    assert(g_sent == before_call + 1);
    char call_keys[32] = {};
    assert(read(input[0], call_keys, sizeof(call_keys) - 1) > 0);
    assert(!strcmp(call_keys, "K 85 1\nK 85 0\n"));
    write_file("media", "3\n");
    g_interruptNext = 0;
    interruptionIfNeeded();
    interruptUserAction();
    source.len = 5;
    onSource(source, 0);
    pthread_mutex_lock(&g_interruptMx);
    assert(g_interruption.poll(nowMs() + 2100, runningSession(), g_auxSource, 3, false) == nbt::Interruption::None);
    pthread_mutex_unlock(&g_interruptMx);
    assert(g_sent == before_call + 1);
    write_file("media", "2\n");
    source.len = sizeof(table);
    onSource(source, 0);
    g_interruptNext = 0;
    interruptionIfNeeded();
    assert(g_sent == before_call + 2);
    assert(read(input[0], call_keys, sizeof(call_keys) - 1) > 0);
    write_file("media", "3\n");
    g_interruptNext = 0;
    interruptionIfNeeded();
    source.len = 5;
    onSource(source, 0);
    usleep(2100000);
    g_interruptNext = 0;
    interruptionIfNeeded();
    assert(g_sent == before_call + 3);
    memset(call_keys, 0, sizeof(call_keys));
    assert(read(input[0], call_keys, sizeof(call_keys) - 1) > 0);
    assert(!strcmp(call_keys, "K 85 1\nK 85 0\n"));
    source.len = 1;
    onSource(source, 0);
    assert(g_lastSource == -1 && access("source", F_OK) != 0);
    source.len = 5;
    onSource(source, 0);
    interruptLink(nbt::most::kDetached, 0);
    assert(g_lastSource == -1 && access("source", F_OK) != 0);
    unlink("media");
    close(input[0]);
    close(input[1]);
    g_fd = -1;
    assert(unlink("hidden") == 0);

    write_file("audioconn",
        "#!/bin/sh\n"
        "if test \"$1\" = -b; then\n"
        "  echo \"$2\" > audio-route.built\n"
        "  if test -f slow-build; then sleep 0.1; fi\n"
        "  if test -f fail-build; then touch audio-route.failed; exit 1; fi\n"
        "else\n"
        "  if test -f fail-remove; then exit 1; fi\n"
        "  rm -f audio-route.built\n"
        "fi\n");
    assert(chmod("audioconn", 0700) == 0);
    write_file("state", "state=running\n");
    write_file("prompt", "");
    promptRouteIfNeeded();
    wait_for_child();
    assert(g_promptBuilt && access("ready", F_OK) == 0);
    assert(unlink("prompt") == 0);
    g_promptNext = 0;
    promptRouteIfNeeded();
    wait_for_child();
    assert(!g_promptBuilt && access("audio-route.built", F_OK) != 0);

    write_file("prompt", "");
    write_file("slow-build", "");
    g_promptNext = 0;
    promptRouteIfNeeded();
    assert(unlink("prompt") == 0);
    wait_for_child();
    assert(!g_promptBuilt && access("ready", F_OK) != 0);
    assert(access("audio-route.built", F_OK) != 0);
    assert(unlink("slow-build") == 0);

    write_file("prompt", "");
    write_file("fail-build", "");
    write_file("fail-remove", "");
    g_promptNext = 0;
    promptRouteIfNeeded();
    wait_for_child();
    assert(g_promptBuilt && access("audio-route.built", F_OK) == 0);
    assert(access("ready", F_OK) != 0);
    assert(unlink("fail-remove") == 0);
    g_promptNext = 0;
    promptRouteIfNeeded();
    wait_for_child();
    assert(!g_promptBuilt && access("audio-route.built", F_OK) != 0);
    assert(!g_promptChild && g_promptDisabled);
    return 0;
}
