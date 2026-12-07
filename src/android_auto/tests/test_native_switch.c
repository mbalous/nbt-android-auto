#define main native_service_main
#include "../nbt_native_service.c"
#undef main

static void check_blocked(int* failed, int type, int present, int expected, const char* scenario)
{
    if (usb_retry_blocked(failed, type, present) != expected) {
        fprintf(stderr, "unexpected USB retry decision: %s\n", scenario);
        exit(1);
    }
}

static void test_retry_admission(void)
{
    int failed = 0;
    check_blocked(&failed, PHONE_ACCESSORY, 1, 0, "first attempt");
    failed = 1;
    check_blocked(&failed, PHONE_ACCESSORY, 1, 1, "matching address proves no identity");
    check_blocked(&failed, PHONE_NORMAL, 1, 1, "changed candidate is not trusted");
    check_blocked(&failed, PHONE_NONE, 1, 1, "multiple candidates are not an unplug");
    check_blocked(&failed, PHONE_INVENTORY_ERROR, 0, 1, "inventory error is not an unplug");
    check_blocked(&failed, PHONE_NONE, 0, 0, "observed empty inventory retires the failed attempt");
    check_blocked(&failed, PHONE_ACCESSORY, 1, 0, "new attempt after unplug");
    if (!usb_session_failed(1, NBT_CAPTURE_END_TRANSPORT) ||
        !usb_session_failed(1, NBT_CAPTURE_END_PEER_VERIFICATION) ||
        !usb_session_failed(0, NBT_CAPTURE_END_REMOVED) ||
        usb_session_failed(1, NBT_CAPTURE_END_REMOVED) ||
        usb_session_failed(1, NBT_CAPTURE_END_CANCELLED) ||
        usb_session_failed(1, NBT_CAPTURE_END_PEER_EXIT)) {
        fprintf(stderr, "unexpected USB session outcome\n");
        exit(1);
    }
}

static void test_inventory_failure(void)
{
    const char* previous = getenv("PATH");
    char* saved = previous ? strdup(previous) : NULL;
    int bus = 0, device = 0;
    g_phone_present = 1;
    g_ignored_n = 0;
    ignore_dev(1, 2, 0x18d1, 0x4ee1);
    if (setenv("PATH", "/nonexistent", 1) || find_phone(&bus, &device) != PHONE_INVENTORY_ERROR ||
        !g_phone_present || g_ignored_n != 1) {
        fprintf(stderr, "failed inventory must not be treated as unplug\n");
        exit(1);
    }
    if (saved) {
        setenv("PATH", saved, 1);
        free(saved);
    } else {
        unsetenv("PATH");
    }
    g_ignored_n = 0;
}

static void inventory_script(const char* path, const char* script)
{
    FILE* file = fopen(path, "w");
    if (!file || fputs(script, file) < 0 || fclose(file) || chmod(path, 0700)) {
        fprintf(stderr, "cannot create inventory fixture\n");
        exit(1);
    }
}

static void test_bounded_inventory(void)
{
    char directory[] = "/tmp/nbt-usb-test-XXXXXX";
    char path[128];
    const char* previous = getenv("PATH");
    char* saved = previous ? strdup(previous) : NULL;
    int bus = -1, device = -1;
    char small[32];
    int status;
    long long began;
    if (!mkdtemp(directory)) exit(1);
    snprintf(path, sizeof(path), "%s/usb", directory);
    inventory_script(path, "#!/bin/sh\nprintf 'USB 0\\nDevice Address : 3\\nVendor : 0x18d1\\nProduct : 0x2d00\\nClass : 0x00\\n'\n");
    if (setenv("PATH", directory, 1) || find_phone(&bus, &device) != PHONE_ACCESSORY || bus != 0 || device != 3)
        exit(1);
    inventory_script(path, "#!/bin/sh\nexit 0\n");
    if (find_phone(&bus, &device) != PHONE_INVENTORY_ERROR || !g_phone_present) exit(1);
    inventory_script(path, "#!/bin/sh\nprintf 'USB 0\\nDevice Address : 3\\n'\n");
    if (find_phone(&bus, &device) != PHONE_INVENTORY_ERROR || !g_phone_present) exit(1);
    inventory_script(path, "#!/bin/sh\nprintf 'USB 0\\n'; exit 1\n");
    if (find_phone(&bus, &device) != PHONE_INVENTORY_ERROR || !g_phone_present) exit(1);
    inventory_script(path, "#!/bin/sh\nprintf 'USB 0\\n'; printf '%0256d\\n' 0\n");
    if (find_phone(&bus, &device) != PHONE_INVENTORY_ERROR || !g_phone_present) exit(1);
    if (read_usb_inventory(small, sizeof(small))) exit(1);
    inventory_script(path, "#!/bin/sh\nprintf 'USB 0\\n\\000'\n");
    if (find_phone(&bus, &device) != PHONE_INVENTORY_ERROR || !g_phone_present) exit(1);
    inventory_script(path, "#!/bin/sh\nexec /bin/sleep 10\n");
    began = ms();
    if (find_phone(&bus, &device) != PHONE_INVENTORY_ERROR || ms() - began > 6000 || !g_phone_present) exit(1);
    if (waitpid(-1, &status, WNOHANG) != -1 || errno != ECHILD) exit(1);
    inventory_script(path, "#!/bin/sh\nprintf 'USB 0\\n'\n");
    if (find_phone(&bus, &device) != PHONE_NONE || g_phone_present) exit(1);
    bus = 0; device = 3; found_v = 0x18d1; found_p = 0x4ee1;
    inventory_script(path, "#!/bin/sh\nprintf 'USB 0\\nDevice Address : 4\\nVendor : 0x18d1\\nProduct : 0x4ee1\\nClass : 0x00\\n'\n");
    if (wait_for_accessory(&bus, &device, 0) != 0) exit(1);
    if (saved) {
        setenv("PATH", saved, 1);
        free(saved);
    } else {
        unsetenv("PATH");
    }
    unlink(path);
    rmdir(directory);
}

static void test_readiness_channel(void)
{
    int p[2];
    int ready = 0;
    char terminal = 0;
    if (capture_setup_expired(1000, 45999, 0) || !capture_setup_expired(1000, 46000, 0) ||
        capture_setup_expired(1000, 46000, 1) || !capture_setup_expired(1000, -1, 0)) {
        fprintf(stderr, "capture startup deadline failed\n");
        exit(1);
    }
    if (pipe(p) || fcntl(p[0], F_SETFL, O_NONBLOCK) < 0 ||
        read_capture_events(p[0], &ready, &terminal) != 0 || write(p[1], "R", 1) != 1 ||
        read_capture_events(p[0], &ready, &terminal) != 1 || !ready || terminal ||
        write(p[1], "S", 1) != 1 || read_capture_events(p[0], &ready, &terminal) != 4 || ready ||
        write(p[1], "R", 1) != 1 || read_capture_events(p[0], &ready, &terminal) != 1 || !ready ||
        write(p[1], "T", 1) != 1 || read_capture_events(p[0], &ready, &terminal) != 0 ||
        terminal != NBT_CAPTURE_END_TRANSPORT) {
        fprintf(stderr, "unexpected readiness channel result\n");
        exit(1);
    }
    close(p[1]);
    if (read_capture_events(p[0], &ready, &terminal) != 2) {
        fprintf(stderr, "closed event channel must report EOF\n");
        exit(1);
    }
    close(p[0]);
    ready = 0;
    terminal = 0;
    if (pipe(p) || fcntl(p[0], F_SETFL, O_NONBLOCK) < 0 ||
        write(p[1], "RS", 2) != 2 || read_capture_events(p[0], &ready, &terminal) != 4 || ready ||
        write(p[1], "SR", 2) != 2 || read_capture_events(p[0], &ready, &terminal) != 1 || !ready ||
        write(p[1], "SN", 2) != 2 || read_capture_events(p[0], &ready, &terminal) != 12 || ready) {
        fprintf(stderr, "coalesced recovery events must retain the latest state\n");
        exit(1);
    }
    close(p[0]);
    close(p[1]);
    ready = 0;
    terminal = 0;
    if (pipe(p) || fcntl(p[0], F_SETFL, O_NONBLOCK) < 0 ||
        write(p[1], "X", 1) != 1 || read_capture_events(p[0], &ready, &terminal) != -1) {
        fprintf(stderr, "invalid event must be rejected\n");
        exit(1);
    }
    close(p[0]);
    close(p[1]);
}

int main(void)
{
    alarm(15);
    test_retry_admission();
    test_inventory_failure();
    test_bounded_inventory();
    test_readiness_channel();
    return 0;
}
