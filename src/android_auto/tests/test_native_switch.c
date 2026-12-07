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

static void test_readiness_channel(void)
{
    int p[2];
    int ready = 0;
    char terminal = 0;
    if (pipe(p) || fcntl(p[0], F_SETFL, O_NONBLOCK) < 0 ||
        read_capture_events(p[0], &ready, &terminal) != 0 || write(p[1], "R", 1) != 1 ||
        read_capture_events(p[0], &ready, &terminal) != 1 || !ready || terminal ||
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
        write(p[1], "X", 1) != 1 || read_capture_events(p[0], &ready, &terminal) != -1) {
        fprintf(stderr, "invalid event must be rejected\n");
        exit(1);
    }
    close(p[0]);
    close(p[1]);
}

int main(void)
{
    test_retry_admission();
    test_inventory_failure();
    test_readiness_channel();
    return 0;
}
