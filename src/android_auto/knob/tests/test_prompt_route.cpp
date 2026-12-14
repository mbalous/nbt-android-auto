#define NBT_AA_STATE_FILE "state"
#define NBT_AA_PROMPT_REQ "prompt"
#define NBT_AA_PROMPT_READY "ready"
#define NBT_AA_HIDDEN_FILE "hidden"
#define NBT_AA_ROUTE_BUILT "audio-route.built"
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

static void expect_panel_output(int fd, const char* expected = "") {
    char keys[64] = {};
    const ssize_t size = read(fd, keys, sizeof(keys) - 1);
    if (*expected)
        assert(size == (ssize_t)strlen(expected) && !strcmp(keys, expected));
    else
        assert(size == -1 && errno == EAGAIN);
}

static void test_panel_keys() {
    int input[2];
    assert(pipe(input) == 0);
    assert(fcntl(input[0], F_SETFL, O_NONBLOCK) == 0);
    g_fd = input[1];
    g_callStateFile = "call.state";
    write_file(g_callStateFile, "1\n");
    nbt::clearAaCallState(g_callStateFile);
    loadMflMap("mfl.map");
    write_file("state", "state=running\n");
    g_lastSource = g_auxSource;

    uint8_t value = 2;
    nbt::most::View panel = {};
    panel.data = &value;
    panel.fblock = 0x15;
    panel.inst = 0x0C;
    panel.fkt = 0xC07;
    panel.op = 0xC;
    onMfl(panel, 0);  // empty payload
    panel.len = 1;
    panel.inst = 2;
    onMfl(panel, 0);
    panel.inst = 0x0C;
    panel.op = 0;
    onMfl(panel, 0);
    panel.op = 0xC;
    expect_panel_output(input[0]);

    onMfl(panel, 0);
    onMfl(panel, 0);
    expect_panel_output(input[0], "K 87 1\nK 87 0\n");
    value = 0xFF;
    onMfl(panel, 0);
    value = 2;
    onMfl(panel, 0);
    expect_panel_output(input[0]);
    value = 1;
    onMfl(panel, 0);
    expect_panel_output(input[0], "K 88 1\nK 88 0\n");

    write_file(NBT_AA_ROUTE_BUILT, "");
    const int otherSources[] = {1, -1, -2};
    for (size_t i = 0; i < sizeof(otherSources) / sizeof(*otherSources); ++i) {
        g_lastSource = otherSources[i];
        value = 0;
        onMfl(panel, 0);
        value = 2;
        onMfl(panel, 0);
        g_lastSource = g_auxSource;
        onMfl(panel, 0);  // still held when the source changes
    }
    write_file("state", "state=stopped\n");
    value = 1;
    onMfl(panel, 0);
    write_file("state", "state=running\n");
    nbt::writeAaCallState(g_callStateFile, true);
    value = 0;
    onMfl(panel, 0);
    value = 2;
    onMfl(panel, 0);
    expect_panel_output(input[0]);
    nbt::writeAaCallState(g_callStateFile, false);
    onMfl(panel, 0);  // still held after the call
    expect_panel_output(input[0]);
    value = 0;
    onMfl(panel, 0);
    value = 2;
    onMfl(panel, 0);
    expect_panel_output(input[0], "K 87 1\nK 87 0\n");
    nbt::clearAaCallState(g_callStateFile);

    assert(symlink("missing-map", "mfl.map") == 0);
    loadMflMap("mfl.map");
    value = 1;
    onMfl(panel, 0);
    expect_panel_output(input[0]);
    assert(unlink("mfl.map") == 0);
    write_file("mfl.map", "");
    loadMflMap("mfl.map");
    onMfl(panel, 0);
    expect_panel_output(input[0]);
    write_file("mfl.map", "C07 01 84\n");
    loadMflMap("mfl.map");
    onMfl(panel, 0);
    expect_panel_output(input[0], "K 84 1\nK 84 0\n");

    assert(unlink("mfl.map") == 0);
    assert(unlink(NBT_AA_ROUTE_BUILT) == 0);
    close(input[0]);
    close(input[1]);
    g_fd = -1;
}

int main(int argc, char** argv) {
    assert(argc == 2 && chdir(argv[1]) == 0);
    test_panel_keys();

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
