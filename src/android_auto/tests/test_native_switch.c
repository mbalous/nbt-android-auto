#define main native_service_main
#include "../nbt_native_service.c"
#undef main

static void check_switch(const char* path, const char* log, int expected)
{
    FILE* file = fopen(path, "w");
    if (!file || fputs(log, file) == EOF || fclose(file) || switch_log_action(path) != expected) {
        fprintf(stderr, "switch decision failed for: %s\n", log);
        exit(1);
    }
}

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

static void gate_assert(int condition, const char* message)
{
    if (!condition) {
        fprintf(stderr, "connection gate: %s\n", message);
        exit(1);
    }
}

static void test_connection_gate(void)
{
    char dir[] = "/tmp/nbt-gate-test-XXXXXX";
    char request[256], grant[256];
    ConnectionGate gate = {0};
    FILE* f;
    gate_assert(mkdtemp(dir) != NULL, "create fixture");
    snprintf(request, sizeof(request), "%s/request", dir);
    snprintf(grant, sizeof(grant), "%s/grant", dir);

    f = fopen(request, "w");
    gate_assert(f && !fclose(f), "create pending request");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 0, 0, 1000), "wait for phone");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 0, 0, 12000), "keep waiting");
    gate_assert(!access(request, F_OK), "request survives waiting without a phone");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 1, 0, 12500), "ambiguous devices cannot consume request");
    gate_assert(!access(request, F_OK), "request survives ambiguous inventory");
    gate_assert(connection_gate(&gate, request, grant, 1, 1, 1, 1, 13000), "grant attached phone");
    gate_assert(access(request, F_OK) && !access(grant, F_OK), "consume request and record grant");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 0, 0, 14000), "track disappearance");
    gate_assert(connection_gate(&gate, request, grant, 1, 1, 1, 1, 17000), "retain grant across re-enumeration");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 0, 0, 18000), "start another absence");
    f = fopen(request, "w");
    gate_assert(f && !fclose(f), "new request during absence");
    gate_assert(!connection_gate(&gate, request, grant, 1, 0, 0, 0, 30000), "failed inventory is not an unplug");
    gate_assert(!access(grant, F_OK), "failed inventory preserves grant");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 0, 0, 31000), "restart absence clock");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 0, 0, 41001), "expire grant after real absence");
    gate_assert(access(grant, F_OK) && !access(request, F_OK), "expire grant without dropping new request");
    gate_assert(connection_gate(&gate, request, grant, 1, 1, 1, 1, 42000), "new request authorizes next attachment");
    gate_assert(!unlink(grant), "remove grant");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 1, 1, 43000), "disabled auto waits without request");
    gate_assert(connection_gate(&gate, request, grant, 0, 1, 1, 1, 44000), "enabling auto takes effect live");
    f = fopen(request, "w");
    gate_assert(f && !fclose(f), "create request before restart");
    gate_assert(connection_gate_start(grant), "clear unobservable attachment on restart");
    gate_assert(access(grant, F_OK) && !access(request, F_OK), "restart retains only explicit request");
    gate_assert(connection_gate(&gate, request, grant, 1, 1, 1, 1, 45000), "pending request survives restart");
    gate_assert(connection_gate_start(grant) && connection_gate_start(grant), "restart handles missing grant");
    gate_assert(!connection_gate(&gate, request, grant, 1, 1, 1, 1, 46000), "restart requires fresh authorization");
    gate_assert(!connection_gate_start(dir), "restart fails closed when grant cannot be removed");
    gate_assert(!rmdir(dir), "remove fixture");
}

int main(void)
{
    char path[] = "/tmp/nbt-switch-test-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0)
        return 1;
    close(fd);
    check_switch(path, "AOA_PROTOCOL_OK version=2\n", AOA_SWITCH_WAIT);
    check_switch(path, "AOA_PROTOCOL_OK version=2\nAOA_START_SENT_INSPECT_USB\n", AOA_SWITCH_WAIT);
    check_switch(path, "AOA_PROTOCOL_OK version=2\nAOA_START_OUTCOME_UNKNOWN_INSPECT_USB_NO_RETRY\n",
                 AOA_SWITCH_WAIT);
    check_switch(path, "AOA_PROTOCOL_UNSUPPORTED\n", AOA_SWITCH_UNSUPPORTED);
    check_switch(path, "AOA_REQUEST id=51 index=0 result=0 status=02000004 bytes=0\n", AOA_SWITCH_UNSUPPORTED);
    check_switch(path, "AOA_REQUEST id=51 index=0 result=0 status=01000000 bytes=1\n", AOA_SWITCH_UNSUPPORTED);
    check_switch(path, "AOA_CONNECT_FAILED code=1\n", AOA_SWITCH_RETRY);
    unlink(path);
    test_reset_target();
    test_connection_gate();
    return 0;
}
