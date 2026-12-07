#define main native_service_main
#include "../nbt_native_service.c"
#undef main

static void check_reset(UsbRetry failed, UsbRetry current, int expected, const char* scenario)
{
    if (usb_retry_matches(failed, current) != expected) {
        fprintf(stderr, "unexpected USB reset decision: %s\n", scenario);
        exit(1);
    }
}

static void test_reset_target(void)
{
    UsbRetry accessory, normal;
    found_aoa = AOA_PRODUCT_ACCESSORY;
    accessory = usb_retry_target(PHONE_ACCESSORY, 0, 3);
    found_v = 0x18d1;
    found_p = 0x4ee1;
    normal = usb_retry_target(PHONE_NORMAL, 0, 3);

    check_reset(accessory, accessory, 1, "stuck accessory");
    check_reset(accessory, usb_retry_target(PHONE_ACCESSORY, 0, 4), 0, "accessory on new address");
    check_reset(accessory, normal, 0, "back in normal mode at same address");
    check_reset(accessory, usb_retry_target(PHONE_NONE, 0, 0), 0, "absent or ambiguous");
    check_reset(normal, normal, 1, "failed AOA switch with same normal-mode target");
    check_reset(normal, accessory, 0, "late AOA enumeration");
    found_p = 0x4ee2;
    check_reset(normal, usb_retry_target(PHONE_NORMAL, 0, 3), 0, "different normal-mode product at same address");
    found_aoa = AOA_PRODUCT_ACCESSORY_ADB;
    check_reset(accessory, usb_retry_target(PHONE_ACCESSORY, 0, 3), 0, "different accessory product at same address");
}

static void test_readiness_channel(void)
{
    int p[2];
    if (pipe(p) || fcntl(p[0], F_SETFL, O_NONBLOCK) < 0 ||
        read_session_ready(p[0]) != 0 || write(p[1], "R", 1) != 1 ||
        read_session_ready(p[0]) != 1 || write(p[1], "X", 1) != 1 ||
        read_session_ready(p[0]) != -1) {
        fprintf(stderr, "unexpected readiness channel result\n");
        exit(1);
    }
    close(p[1]);
    if (read_session_ready(p[0]) != -1) {
        fprintf(stderr, "closed readiness channel must fail\n");
        exit(1);
    }
    close(p[0]);
}

int main(void)
{
    test_reset_target();
    test_readiness_channel();
    return 0;
}
