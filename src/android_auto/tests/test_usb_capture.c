#include <pthread.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int fake_clock_enabled;
static time_t fake_clock_seconds;
static int fake_clock_gettime(clockid_t id, struct timespec* value)
{
    if (fake_clock_enabled && id == CLOCK_MONOTONIC) {
        value->tv_sec = fake_clock_seconds;
        value->tv_nsec = 0;
        fake_clock_seconds += 6;
        return 0;
    }
    return clock_gettime(id, value);
}

static int fake_window_open(const char* path, int flags, ...)
{
    (void)path; (void)flags;
    errno = EACCES;
    return -1;
}

static uid_t fake_uid(void) { return 0; }

#define NBT_AA_CAPTURE
#define clock_gettime fake_clock_gettime
#define open fake_window_open
#define geteuid fake_uid
#define main nbt_android_auto_main
#include "../nbt_android_auto.c"
#undef main
#undef open
#undef geteuid
#include "../usb_capture_transport.c"
#undef clock_gettime

struct usbd_urb { int unused; };
struct usbd_pipe { int unused; };
struct usbd_device { int unused; };
struct usbd_connection { int unused; };
struct usbd_desc_node { int unused; };

static pthread_mutex_t fake_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t fake_condition = PTHREAD_COND_INITIALIZER;
static int fake_setup_rc, fake_submit_rc, fake_completion_rc, fake_pending, fake_submitted, fake_io_calls, fake_aborts;
static int fake_zlp_failure, fake_abort_no_callback, fake_keep_status_on_abort;
static int fake_aoa, fake_request_id, fake_request_index, fake_request_size, fake_start_count;
static int fake_remove_at_identity, fake_signal;
static int fake_transition, fake_attach_count, fake_detach_count, fake_detach_rc;
static int fake_connect_count, fake_disconnect_count;
static int fake_connect_extra, fake_bad_filter;
static uint32_t fake_read_pause_ms;
static int fake_pipe_opens, fake_pipe_closes, fake_reset_count, fake_capture_count, fake_missing_endpoints;
static int fake_open_failure;
static int fake_reset_error, fake_capture_enodev;
static unsigned fake_first_attempt = 1;
static int fake_alloc_call, fake_alloc_failure, fake_allocated, fake_freed;
static char fake_capture_events[3];
static int fake_capture_ready[3];
static _Uint32t fake_status, fake_actual;
static void (*fake_callback)(struct usbd_urb*, struct usbd_pipe*, void*);
static struct usbd_urb* fake_urb;
static void* fake_context;
static struct usbd_pipe fake_pipe;
static struct usbd_device fake_device;
static struct usbd_connection fake_connection;
static usbd_device_instance_t fake_enumerated;
static struct usbd_desc_node fake_node;
static usbd_descriptors_t fake_device_desc, fake_in_desc, fake_out_desc;
static usbd_interface_descriptor_t fake_interface_desc;

int usbd_connect(usbd_connect_parm_t* params, struct usbd_connection** connection)
{
    ++fake_connect_count;
    if (params->ident->vendor != USBD_CONNECT_WILDCARD || params->ident->device != USBD_CONNECT_WILDCARD)
        fake_bad_filter = 1;
    *connection = &fake_connection;
    params->funcs->insertion(*connection, &fake_enumerated);
    if (fake_connect_extra) {
        usbd_device_instance_t other = fake_enumerated;
        other.devno = 8;
        other.ident.vendor = 0x9876;
        other.ident.device = 0x5432;
        params->funcs->insertion(*connection, &other);
    }
    return EOK;
}

int usbd_disconnect(struct usbd_connection* connection)
{
    (void)connection;
    ++fake_disconnect_count;
    return EOK;
}

usbd_interface_descriptor_t* usbd_interface_descriptor(struct usbd_device* device, uint8_t config, uint8_t iface,
                                                        uint8_t alternate, struct usbd_desc_node** node)
{
    (void)device; (void)config; (void)iface; (void)alternate;
    *node = &fake_node;
    return &fake_interface_desc;
}

int usbd_attach(struct usbd_connection* connection, usbd_device_instance_t* instance, size_t flags,
                struct usbd_device** device)
{
    (void)connection; (void)instance; (void)flags;
    ++fake_attach_count;
    *device = &fake_device;
    return EOK;
}

int usbd_detach(struct usbd_device* device)
{
    (void)device;
    ++fake_detach_count;
    return fake_detach_rc;
}

usbd_descriptors_t* usbd_parse_descriptors(struct usbd_device* device, struct usbd_desc_node* parent,
                                          uint8_t type, int index, struct usbd_desc_node** node)
{
    (void)device; (void)parent;
    *node = &fake_node;
    if (type == USB_DESC_DEVICE) return &fake_device_desc;
    if (type == USB_DESC_ENDPOINT && fake_missing_endpoints) return NULL;
    if (type == USB_DESC_ENDPOINT && index == 0) return &fake_in_desc;
    if (type == USB_DESC_ENDPOINT && index == 1) return &fake_out_desc;
    return NULL;
}

int usbd_open_pipe(struct usbd_device* device, usbd_descriptors_t* desc, struct usbd_pipe** pipe)
{
    (void)device; (void)desc;
    if (fake_open_failure && --fake_open_failure == 0) return EIO;
    ++fake_pipe_opens;
    *pipe = &fake_pipe;
    return EOK;
}

int usbd_close_pipe(struct usbd_pipe* pipe)
{
    (void)pipe;
    ++fake_pipe_closes;
    return EOK;
}

struct usbd_urb* usbd_alloc_urb(struct usbd_urb* unused)
{
    struct usbd_urb* result;
    (void)unused;
    if (++fake_alloc_call == fake_alloc_failure) return NULL;
    result = (struct usbd_urb*)malloc(sizeof(struct usbd_urb));
    if (result) ++fake_allocated;
    return result;
}

struct usbd_urb* usbd_free_urb(struct usbd_urb* urb) { if (urb) ++fake_freed; free(urb); return NULL; }
void* usbd_alloc(size_t size)
{
    void* result;
    if (++fake_alloc_call == fake_alloc_failure) return NULL;
    result = malloc(size);
    if (result) ++fake_allocated;
    return result;
}
void usbd_free(void* memory) { if (memory) ++fake_freed; free(memory); }

int usbd_reset_device(struct usbd_device* device)
{
    (void)device;
    ++fake_reset_count;
    if (fake_reset_error) return fake_reset_error;
    gone = 1;
    return EOK;
}

int nbt_video_capture_run(nbt_capture_transfer transfer, nbt_capture_cancel cancel,
                          nbt_capture_stop_requested stop_requested, nbt_capture_snapshot snapshot, void* context,
                          const char* prefix, unsigned read_size, char* terminal, int* stable)
{
    const char* text = getenv("NBT_AA_READY_FD");
    char ready = NBT_CAPTURE_READY;
    struct capture_usb* transport = (struct capture_usb*)context;
    (void)transfer; (void)cancel; (void)stop_requested; (void)snapshot; (void)prefix; (void)read_size;
    if (transport->attempt != fake_first_attempt + (unsigned)fake_capture_count) {
        fprintf(stderr, "incorrect USB capture attempt number\n");
        exit(1);
    }
    if (fake_capture_enodev)
        transport->stale_device = 1;
    if (fake_capture_ready[fake_capture_count] && text && write(atoi(text), &ready, 1) != 1) return 3;
    *terminal = fake_capture_events[fake_capture_count++];
    *stable = 0;
    return *terminal == NBT_CAPTURE_END_PEER_EXIT ? 0 : 3;
}

int usbd_setup_bulk(struct usbd_urb* urb, uint32_t flags, void* buffer, uint32_t size)
{
    (void)urb; (void)flags; (void)buffer; (void)size;
    return EOK;
}

int usbd_setup_vendor(struct usbd_urb* urb, uint32_t flags, uint16_t request_id, uint16_t type,
                      uint16_t value, uint16_t index, void* buffer, uint32_t size)
{
    (void)urb; (void)flags; (void)type; (void)value;
    fake_request_id = request_id;
    fake_request_index = index;
    fake_request_size = size;
    if (fake_aoa && request_id == 51 && size == 2) {
        ((unsigned char*)buffer)[0] = 2;
        ((unsigned char*)buffer)[1] = 0;
    }
    return fake_setup_rc;
}

int usbd_io(struct usbd_urb* urb, struct usbd_pipe* pipe,
            void (*callback)(struct usbd_urb*, struct usbd_pipe*, void*), void* context, uint32_t timeout)
{
    int rc, pending;
    pthread_mutex_lock(&fake_mutex);
    ++fake_io_calls;
    if (fake_aoa && fake_request_id == 53) ++fake_start_count;
    if (fake_aoa && fake_request_id == 52 && fake_request_index == fake_remove_at_identity)
        gone = 1;
    rc = fake_submit_rc;
    pending = fake_pending;
    if (fake_read_pause_ms >= timeout && fake_read_pause_ms) {
        fake_status = 0x02000005U;
        fake_actual = 0;
    }
    if (!rc) {
        fake_urb = urb;
        fake_callback = callback;
        fake_context = context;
        fake_submitted = 1;
        pthread_cond_signal(&fake_condition);
    }
    pthread_mutex_unlock(&fake_mutex);
    if (fake_aoa && fake_request_id == 53 && fake_transition) {
        usbd_device_instance_t replacement = selected;
        if (fake_transition != 4) removed(NULL, &selected);
        replacement.devno = fake_transition == 6 ? selected.devno : 4;
        replacement.generation = 2;
        replacement.ident.vendor = 0x18d1;
        replacement.ident.device = 0x2d01;
        if (fake_transition != 5) inserted(NULL, &replacement);
        if (fake_transition == 3) {
            replacement.devno = 5;
            inserted(NULL, &replacement);
        }
        if (fake_transition == 2) rc = EIO;
    }
    if (!rc && !pending && callback)
        callback(urb, pipe, context);
    return rc;
}

int usbd_urb_status(struct usbd_urb* urb, uint32_t* status, uint32_t* actual)
{
    int rc;
    (void)urb;
    pthread_mutex_lock(&fake_mutex);
    *status = fake_status;
    *actual = fake_actual;
    if (fake_aoa) *actual = fake_request_size;
    rc = fake_completion_rc;
    if (fake_zlp_failure && fake_io_calls == 2) {
        *status = 0x02000005U;
        *actual = 0;
        rc = EIO;
    }
    pthread_mutex_unlock(&fake_mutex);
    return rc;
}

int usbd_abort_pipe(struct usbd_pipe* pipe)
{
    void (*callback)(struct usbd_urb*, struct usbd_pipe*, void*);
    struct usbd_urb* urb;
    void* context;
    pthread_mutex_lock(&fake_mutex);
    ++fake_aborts;
    if (!fake_keep_status_on_abort)
        fake_completion_rc = EINTR;
    callback = fake_callback;
    urb = fake_urb;
    context = fake_context;
    pthread_mutex_unlock(&fake_mutex);
    if (!fake_abort_no_callback)
        callback(urb, pipe, context);
    return EOK;
}

static void require_test(int ok, const char* message)
{
    if (!ok) {
        fprintf(stderr, "USB capture: %s\n", message);
        exit(1);
    }
}

static void reset_fake(void)
{
    fake_setup_rc = fake_submit_rc = fake_completion_rc = fake_pending = fake_submitted = fake_io_calls = fake_aborts = 0;
    fake_zlp_failure = fake_abort_no_callback = fake_keep_status_on_abort = 0;
    fake_aoa = fake_request_id = fake_request_index = fake_request_size = fake_start_count = fake_signal = 0;
    fake_remove_at_identity = -1;
    fake_read_pause_ms = 0;
    fake_transition = fake_attach_count = fake_detach_count = fake_detach_rc = 0;
    fake_connect_count = fake_disconnect_count = 0;
    fake_connect_extra = fake_bad_filter = 0;
    fake_alloc_call = fake_alloc_failure = fake_allocated = fake_freed = 0;
    fake_status = USBD_STATUS_CMP;
    fake_actual = 0;
}

int nbt_video_capture_stopped(void) { return fake_signal; }
void nbt_video_capture_request_stop(void) { fake_signal = 1; }

static void test_competing_device(void)
{
    usbd_device_instance_t original, competitor;
    memset(&original, 0, sizeof(original));
    target_bus = original.path = 1;
    target_device = original.devno = 3;
    target_vendor = original.ident.vendor = 0x18d1;
    target_product = original.ident.device = 0x2d00;
    original.generation = 1;
    competitor = original;
    competitor.devno = 4;
    competitor.ident.device = 0x2d01;
    found = gone = competing_device = 0;
    observe_accessories = 1;
    inserted(NULL, &original);
    require_test(target_available(), "one observed accessory is available");
    inserted(NULL, &competitor);
    require_test(!target_available() && wired_guard(NULL) == NBT_CAPTURE_END_UNKNOWN,
                 "second accessory blocks recovery");
    removed(NULL, &competitor);
    require_test(!target_available(), "competing accessory remains ambiguous after removal");
    competing_device = 0;
    competitor.ident.vendor = 0x1234;
    competitor.ident.device = 0x5678;
    inserted(NULL, &competitor);
    require_test(!target_available() && wired_guard(NULL) == NBT_CAPTURE_END_UNKNOWN,
                 "second normal-mode candidate blocks recovery");
    found = gone = competing_device = observe_accessories = 0;
}

static void test_transport_open_cleanup(void)
{
    struct capture_usb transport;
    struct usbd_device device;
    usbd_device_instance_t instance;
    int failure;
    memset(&instance, 0, sizeof(instance));
    memset(&fake_in_desc, 0, sizeof(fake_in_desc));
    memset(&fake_out_desc, 0, sizeof(fake_out_desc));
    fake_in_desc.endpoint.bmAttributes = fake_out_desc.endpoint.bmAttributes = USB_ATTRIB_BULK;
    fake_in_desc.endpoint.bEndpointAddress = 0x81;
    fake_out_desc.endpoint.bEndpointAddress = 0x02;
    fake_in_desc.endpoint.wMaxPacketSize = fake_out_desc.endpoint.wMaxPacketSize = 512;
    fake_missing_endpoints = 0;
    for (failure = 1; failure <= 4; ++failure) {
        reset_fake();
        fake_pipe_opens = fake_pipe_closes = fake_open_failure = 0;
        fake_alloc_failure = failure;
        require_test(capture_usb_open(&transport, &device, &instance, 16384, 1, removal_snapshot, NULL) == -1,
                     "allocation failure rejects transport");
        capture_usb_close(&transport);
        require_test(fake_allocated == fake_freed && fake_pipe_opens == fake_pipe_closes,
                     "partial transport initialization is released once");
    }
    reset_fake();
    fake_pipe_opens = fake_pipe_closes = 0;
    fake_open_failure = 2;
    require_test(capture_usb_open(&transport, &device, &instance, 16384, 1, removal_snapshot, NULL) == 0 &&
                 fake_pipe_opens == fake_pipe_closes, "second pipe failure closes the first pipe");
}

static void test_owned_switch(void)
{
    struct usbd_device* device;
    usbd_device_instance_t instance;
    int scenario;
    for (scenario = 1; scenario <= 10; ++scenario) {
        char result;
        reset_fake();
        memset(&instance, 0, sizeof(instance));
        target_bus = instance.path = 1;
        target_device = instance.devno = 3;
        target_vendor = instance.ident.vendor = 0x1234;
        target_product = instance.ident.device = 0x5678;
        instance.generation = 1;
        found = gone = competing_device = 0;
        transition_armed = transition_seen = transition_present = 0;
        observe_accessories = normal_transition = 1;
        initial_stop = 0;
        fake_aoa = 1;
        fake_clock_enabled = 1;
        fake_clock_seconds = 100;
        fake_transition = scenario <= 4 ? scenario : 0;
        if (scenario == 5) fake_status = 0x02000004U;
        if (scenario == 6) fake_signal = 1;
        if (scenario == 7) fake_remove_at_identity = 2;
        if (scenario == 8) fake_transition = 5;
        if (scenario == 9) fake_transition = 6;
        if (scenario == 10) { fake_transition = 1; fake_detach_rc = EIO; }
        inserted(NULL, &instance);
        device = &fake_device;
        result = wired_switch_and_attach(NULL, &device, &instance);
        if (scenario == 1 || scenario == 2 || scenario == 9) {
            require_test(!result && fake_attach_count == 1 && fake_detach_count == 1 &&
                         instance.ident.vendor == 0x18d1 && instance.ident.device == 0x2d01 &&
                         instance.devno == (scenario == 9 ? 3 : 4) && instance.generation == 2 &&
                         fake_start_count == 1,
                         "START success or unknown outcome observes one fresh accessory on the same connection");
        } else if (scenario == 3) {
            require_test(result == NBT_CAPTURE_END_UNKNOWN && !fake_attach_count,
                         "competing accessory prevents attachment");
        } else if (scenario == 4) {
            require_test(result == NBT_CAPTURE_END_TIMEOUT && !fake_attach_count,
                         "accessory without observed normal removal is not admitted");
        } else if (scenario == 5) {
            require_test(result == NBT_CAPTURE_END_UNSUPPORTED && !fake_start_count,
                         "unsupported protocol does not send START");
        } else if (scenario == 6) {
            require_test(result == NBT_CAPTURE_END_CANCELLED && !fake_io_calls,
                         "cancelled initial attempt does not issue USB requests");
        } else if (scenario == 7) {
            require_test(result == NBT_CAPTURE_END_REMOVED && !fake_start_count && !fake_attach_count,
                         "normal-mode removal before START retires the attempt");
        } else if (scenario == 8) {
            require_test(result == NBT_CAPTURE_END_REMOVED && fake_start_count == 1 && !fake_attach_count,
                         "observed removal without an accessory permits fresh admission");
        } else {
            require_test(result == NBT_CAPTURE_END_UNKNOWN && !device && fake_detach_count == 1 && !fake_attach_count,
                         "uncertain detach is not repeated and cannot attach the new device");
        }
        require_test(fake_allocated == fake_freed, "initial switch releases control resources");
    }
    found = gone = competing_device = observe_accessories = normal_transition = 0;
    initial_stop = fake_signal = fake_clock_enabled = 0;
}

struct event_receiver { int fd; char events[16]; size_t count; int failed; };

static void* receive_events(void* context)
{
    struct event_receiver* receiver = (struct event_receiver*)context;
    char event, ack = 'A';
    ssize_t n;
    while ((n = read(receiver->fd, &event, 1)) == 1) {
        if (receiver->count == sizeof(receiver->events)) {
            receiver->failed = 1;
            break;
        }
        receiver->events[receiver->count++] = event;
        if (event == NBT_CAPTURE_PREPARE && write(receiver->fd, &ack, 1) != 1) {
            receiver->failed = 1;
            break;
        }
    }
    if (n < 0) receiver->failed = 1;
    return NULL;
}

static void test_owner_entrypoint(void)
{
    int scenario;
    for (scenario = 0; scenario <= 2; ++scenario) {
        int accessory = scenario == 1;
        int p[2], result;
        char fd_text[24];
        char *argv[] = {"nbt_android_auto", accessory ? "--capture-video" : "--connect-wired", "1", "3", NULL};
        struct event_receiver receiver;
        pthread_t thread;
        reset_fake();
        found = gone = competing_device = observe_accessories = normal_transition = 0;
        transition_armed = transition_seen = transition_present = 0;
        initial_stop = 0;
        removed_at_ms = -1;
        fake_pipe_opens = fake_pipe_closes = fake_capture_count = 0;
        fake_missing_endpoints = fake_open_failure = 0;
        memset(&fake_in_desc, 0, sizeof(fake_in_desc));
        memset(&fake_out_desc, 0, sizeof(fake_out_desc));
        fake_in_desc.endpoint.bmAttributes = fake_out_desc.endpoint.bmAttributes = USB_ATTRIB_BULK;
        fake_in_desc.endpoint.bEndpointAddress = 0x81;
        fake_out_desc.endpoint.bEndpointAddress = 0x02;
        fake_in_desc.endpoint.wMaxPacketSize = fake_out_desc.endpoint.wMaxPacketSize = 512;
        memset(&fake_enumerated, 0, sizeof(fake_enumerated));
        fake_enumerated.path = 1;
        fake_enumerated.devno = 3;
        fake_enumerated.generation = 1;
        fake_enumerated.ident.vendor = accessory ? 0x18d1 : 0x1234;
        fake_enumerated.ident.device = accessory ? 0x2d01 : 0x5678;
        fake_aoa = !accessory;
        fake_transition = accessory ? 0 : 1;
        fake_connect_extra = scenario == 2;
        fake_clock_enabled = 1;
        fake_clock_seconds = 100;
        memset(fake_capture_events, 0, sizeof(fake_capture_events));
        memset(fake_capture_ready, 0, sizeof(fake_capture_ready));
        fake_capture_events[0] = NBT_CAPTURE_END_PEER_EXIT;
        fake_capture_ready[0] = 1;
        require_test(!socketpair(AF_UNIX, SOCK_STREAM, 0, p), "create entrypoint event channel");
        memset(&receiver, 0, sizeof(receiver));
        receiver.fd = p[0];
        require_test(!pthread_create(&thread, NULL, receive_events, &receiver), "start entrypoint supervisor");
        snprintf(fd_text, sizeof(fd_text), "%d", p[1]);
        require_test(!setenv("NBT_AA_READY_FD", fd_text, 1) && !setenv("NBT_AA_LIVE_FIFO", "fake", 1) &&
                     !setenv("NBT_PHONE_ID", "1234:5678", 1) && !setenv("NBT_AOA_PRODUCT", "2d01", 1),
                     "configure entrypoint");
        result = nbt_android_auto_main(4, argv);
        close(p[1]);
        require_test(!pthread_join(thread, NULL), "join entrypoint supervisor");
        close(p[0]);
        if (scenario == 2) {
            require_test(result == 3 && !receiver.failed && receiver.count == 2 &&
                         !memcmp(receiver.events, "SU", 2) && !fake_attach_count && !fake_io_calls,
                         "multiple initial candidates are rejected before attaching");
        } else {
            require_test(result == 0 && !receiver.failed && receiver.count == 4 &&
                         !memcmp(receiver.events, "SNRB", 4),
                         "entrypoint prepares before capture and reports readiness");
            require_test(fake_attach_count == (accessory ? 1 : 2) && fake_detach_count == fake_attach_count &&
                         fake_pipe_opens == fake_pipe_closes, "entrypoint releases attached resources");
        }
        require_test(fake_connect_count == 1 && fake_disconnect_count == 1 && !fake_bad_filter,
                     "one wildcard observer owns admission through teardown");
    }
    unsetenv("NBT_AA_READY_FD");
    unsetenv("NBT_AA_LIVE_FIFO");
    unsetenv("NBT_PHONE_ID");
    unsetenv("NBT_AOA_PRODUCT");
    fake_clock_enabled = 0;
    found = gone = competing_device = observe_accessories = normal_transition = 0;
    alarm(15);
}

static void test_owned_recovery(void)
{
    struct usbd_device device;
    usbd_device_instance_t instance;
    int p[2], scenario;
    char fd_text[24];
    static const char* const expected[] = {"RSNRB", "RSNRSD", "RSD", "F", "U", "SNRB", "RSNRSG", "RG", "RSNRSL"};
    memset(&instance, 0, sizeof(instance));
    memset(&fake_in_desc, 0, sizeof(fake_in_desc));
    memset(&fake_out_desc, 0, sizeof(fake_out_desc));
    fake_in_desc.endpoint.bmAttributes = fake_out_desc.endpoint.bmAttributes = USB_ATTRIB_BULK;
    fake_in_desc.endpoint.bEndpointAddress = 0x81;
    fake_out_desc.endpoint.bEndpointAddress = 0x02;
    fake_in_desc.endpoint.wMaxPacketSize = fake_out_desc.endpoint.wMaxPacketSize = 512;
    for (scenario = 0; scenario < 9; ++scenario) {
        struct event_receiver receiver;
        pthread_t thread;
        reset_fake();
        found = 1; gone = 0;
        fake_aoa = 1;
        fake_clock_enabled = 1;
        fake_clock_seconds = 100;
        fake_pipe_opens = fake_pipe_closes = fake_reset_count = fake_capture_count = 0;
        fake_missing_endpoints = scenario == 4;
        fake_open_failure = scenario == 5;
        fake_reset_error = scenario == 6 ? ENODEV : scenario == 8 ? EIO : 0;
        fake_capture_enodev = scenario == 7;
        fake_first_attempt = scenario == 5 ? 2 : 1;
        memset(fake_capture_events, 0, sizeof(fake_capture_events));
        memset(fake_capture_ready, 0, sizeof(fake_capture_ready));
        fake_capture_events[0] = scenario == 3 ? NBT_CAPTURE_END_PEER_VERIFICATION : NBT_CAPTURE_END_TRANSPORT;
        fake_capture_ready[0] = scenario != 3;
        if (scenario == 5) fake_capture_events[0] = NBT_CAPTURE_END_PEER_EXIT;
        fake_capture_events[1] = scenario == 1 || scenario == 6 || scenario == 8 ?
                                 NBT_CAPTURE_END_TLS : NBT_CAPTURE_END_PEER_EXIT;
        fake_capture_ready[1] = 1;
        if (scenario == 2) fake_remove_at_identity = 2;
        require_test(!socketpair(AF_UNIX, SOCK_STREAM, 0, p), "create recovery event channel");
        memset(&receiver, 0, sizeof(receiver));
        receiver.fd = p[0];
        require_test(!pthread_create(&thread, NULL, receive_events, &receiver), "start event receiver");
        snprintf(fd_text, sizeof(fd_text), "%d", p[1]);
        require_test(!setenv("NBT_AA_READY_FD", fd_text, 1) && !setenv("NBT_AA_LIVE_FIFO", "fake", 1),
                     "configure fake live capture");
        require_test(wired_capture(&device, &instance) == (scenario == 0 || scenario == 5 ? 0 : 3),
                     "capture outcome");
        require_test(!pthread_join(thread, NULL), "join event receiver");
        require_test(!receiver.failed && receiver.count == strlen(expected[scenario]) &&
                     !memcmp(receiver.events, expected[scenario], receiver.count),
                     "capture readiness and terminal events");
        close(p[0]);
        require_test(fake_pipe_opens == fake_pipe_closes, "all opened pipes closed before returning");
        if (scenario == 0)
            require_test(fake_capture_count == 2 && fake_start_count == 1 && !fake_reset_count,
                         "reswitch uses one attachment and starts a fresh session");
        else if (scenario == 1)
            require_test(fake_capture_count == 2 && fake_start_count == 1 && fake_reset_count == 1,
                         "reset removal prevents another session on the old attachment");
        else if (scenario == 2)
            require_test(fake_capture_count == 1 && !fake_start_count && !fake_reset_count,
                         "removal during reswitch forbids START and reset");
        else if (scenario == 3)
            require_test(fake_capture_count == 1 && !fake_start_count && !fake_reset_count,
                         "certificate failure never initiates recovery");
        else if (scenario == 4)
            require_test(!fake_capture_count && !fake_start_count && !fake_reset_count,
                         "missing endpoints report an unknown terminal event");
        else if (scenario == 5)
            require_test(fake_capture_count == 1 && fake_start_count == 1 && !fake_reset_count,
                         "pipe open failure recovers on the same attached device");
        else if (scenario == 6)
            require_test(fake_capture_count == 2 && fake_start_count == 1 && fake_reset_count == 1 && !gone,
                         "reset ENODEV never reuses the handle or claims a removal callback");
        else if (scenario == 7)
            require_test(fake_capture_count == 1 && !fake_start_count && !fake_reset_count,
                         "transfer ENODEV does not attempt another transaction on the handle");
        else
            require_test(fake_capture_count == 2 && fake_start_count == 1 && fake_reset_count == 1 && !gone,
                         "a failed reset preserves the original TLS failure");
    }
    unsetenv("NBT_AA_READY_FD");
    unsetenv("NBT_AA_LIVE_FIFO");
    fake_reset_error = fake_capture_enodev = 0;
    fake_clock_enabled = 0;
    found = gone = 0;
}

static void test_prepare_failures(void)
{
    struct wired_session session;
    int p[2];
    char reply = 'X', event;
    memset(&session, 0, sizeof(session));
    reset_fake();
    stop_initial(SIGTERM);
    require_test(initial_stop && fake_signal, "initial cancellation is propagated to the capture bridge");
    initial_stop = fake_signal = 0;
    found = 1; gone = 0;
    fake_clock_enabled = 1; fake_clock_seconds = 100;
    require_test(!socketpair(AF_UNIX, SOCK_STREAM, 0, p), "create preparation channel");
    session.event_fd = p[1];
    fake_signal = 1;
    require_test(wired_prepare(&session) == NBT_CAPTURE_END_CANCELLED, "cancelled recovery does not prepare");
    fake_signal = 0; gone = 1;
    require_test(wired_prepare(&session) == NBT_CAPTURE_END_REMOVED, "removed device does not prepare");
    gone = 0;
    require_test(recv(p[0], &event, 1, MSG_DONTWAIT) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK),
                 "interrupted recovery sends no preparation request");
    require_test(write(p[0], &reply, 1) == 1 && wired_prepare(&session) == NBT_CAPTURE_END_UNKNOWN,
                 "invalid acknowledgement stops recovery");
    require_test(read(p[0], &event, 1) == 1 && event == NBT_CAPTURE_PREPARE, "preparation request sent");
    fake_clock_seconds = 100;
    require_test(wired_prepare(&session) == NBT_CAPTURE_END_UNKNOWN, "missing acknowledgement times out");
    close(p[0]);
    require_test(wired_prepare(&session) == NBT_CAPTURE_END_UNKNOWN, "closed channel stops recovery");
    close(p[1]);
    session.event_fd = -1;
    fake_clock_enabled = 0;
    found = gone = 0;
}

struct transfer_args { struct capture_usb* capture; unsigned char data[8192]; unsigned size; int result; };
static void* read_transfer(void* context)
{
    struct transfer_args* args = (struct transfer_args*)context;
    args->result = capture_transfer(args->capture, 1, args->data, &args->size);
    return NULL;
}

int main(void)
{
    struct capture_usb c;
    struct usbd_urb urb;
    struct usbd_pipe pipe;
    unsigned char dma[8192], out_dma[8192], out[512];
    struct transfer_args args;
    pthread_t thread;
    unsigned size;
    _Uint32t actual, request_status;
    pid_t child;
    int status;
    alarm(15);
    reset_fake();
    fake_actual = 2;
    require_test(request(&urb, &pipe, dma, 51, 0, 2, 1, &actual, &request_status) &&
                 actual == 2 && request_status == USBD_STATUS_CMP, "AOA protocol request completes");
    reset_fake();
    fake_actual = 3;
    require_test(!identity_request(&urb, &pipe, dma, 0, 4), "short AOA identity write fails before START");
    reset_fake();
    fake_actual = 4;
    require_test(identity_request(&urb, &pipe, dma, 0, 4), "complete AOA identity write succeeds");
    reset_fake();
    fake_setup_rc = EIO;
    require_test(!identity_request(&urb, &pipe, dma, 0, 4) && fake_io_calls == 0,
                 "failed AOA setup is never submitted");
    reset_fake();
    fake_status = 0x02000004U;
    require_test(!request(&urb, &pipe, dma, 51, 0, 2, 1, &actual, &request_status) &&
                 request_status == 0x02000004U, "AOA protocol stall is reported");
    reset_fake();
    fake_status = 0x02000004U;
    fake_completion_rc = EIO;
    require_test(!request(&urb, &pipe, dma, 51, 0, 2, 1, &actual, &request_status) &&
                 request_status == 0, "failed status query cannot classify a stale result");
    reset_fake();
    fake_status = 0x02000004U;
    fake_submit_rc = EIO;
    require_test(!request(&urb, &pipe, dma, 51, 0, 2, 1, &actual, &request_status) &&
                 request_status == 0, "failed submission cannot classify a stale result");
    reset_fake();
    found = 1; gone = 0; fake_aoa = 1;
    require_test(aoa_start(&urb, &pipe, dma, AOA_RECOVERY) == AOA_EXIT_STARTED &&
                 fake_start_count == 1 && fake_io_calls == 8, "reswitch sends one START");
    reset_fake();
    found = 1; gone = 0; fake_aoa = 1; fake_remove_at_identity = 2;
    require_test(aoa_start(&urb, &pipe, dma, AOA_RECOVERY) == 3 && !fake_start_count,
                 "removal stops identity writes before START");
    reset_fake();
    found = 1; gone = 0; fake_aoa = 1; fake_signal = 1;
    require_test(aoa_start(&urb, &pipe, dma, AOA_RECOVERY) == 3 && !fake_start_count,
                 "cancellation forbids START");
    found = gone = 0;
    memset(&c, 0, sizeof(c));
    c.removal_snapshot = removal_snapshot;
    c.urb[1] = &urb;
    c.pipe[1] = &pipe;
    c.dma[1] = dma;
    c.capacity[1] = sizeof(dma);
    c.urb[0] = &urb;
    c.pipe[0] = &pipe;
    c.dma[0] = out_dma;
    c.capacity[0] = sizeof(out_dma);
    c.out_max_packet = 512;
    memset(out, 0, sizeof(out));
    require_test(!usb_transfer_lifecycle_init(&c.lifecycle), "initialize lifecycle");
    require_test(!pthread_mutex_init(&c.diagnostics_mutex, NULL), "initialize diagnostics");
    reset_fake();
    fake_status = 0x02000005U;
    fake_actual = 5632;
    memset(&args, 0, sizeof(args));
    args.capture = &c;
    args.size = sizeof(args.data);
    read_transfer(&args);
    require_test(!args.result && fake_io_calls == 1 && c.diagnostics[1].failures == 1 &&
                 c.diagnostics[1].first_actual == 5632,
                 "partial no-answer fails without replay");

    reset_fake();
    fake_submit_rc = ENOSPC;
    args.size = sizeof(args.data);
    read_transfer(&args);
    require_test(!args.result && fake_io_calls == 1, "undocumented submission error is not retried");

    reset_fake();
    fake_read_pause_ms = 9000;
    fake_actual = 4;
    memcpy(dma, "test", 4);
    args.size = sizeof(args.data);
    read_transfer(&args);
    require_test(args.result && args.size == 4 && !memcmp(args.data, "test", 4) && fake_io_calls == 1,
                 "read resumes after 9 seconds of simulated silence without resubmitting");

    reset_fake();
    fake_read_pause_ms = 11000;
    args.size = sizeof(args.data);
    read_transfer(&args);
    require_test(!args.result && fake_io_calls == 1 && !c.stale_device,
                 "a sustained read stall fails without replay or classification as a stale attachment");

    reset_fake();
    fake_completion_rc = ETIMEDOUT;
    args.size = sizeof(args.data);
    read_transfer(&args);
    require_test(!args.result && fake_io_calls == 1 && c.timed_out && !c.stale_device,
                 "a timeout is recorded without marking the attachment stale");

    reset_fake();
    c.timed_out = 0;
    fake_completion_rc = ENODEV;
    args.size = sizeof(args.data);
    read_transfer(&args);
    require_test(!args.result && fake_io_calls == 1 && c.stale_device && !c.timed_out,
                 "a status-query ENODEV marks a stale attachment, not a stalled read");

    reset_fake();
    fake_actual = 1;
    size = sizeof(out);
    require_test(!capture_transfer(&c, 0, out, &size) && fake_io_calls == 1,
                 "short OUT is not replayed");
    reset_fake();
    fake_actual = sizeof(out);
    fake_zlp_failure = 1;
    size = sizeof(out);
    require_test(!capture_transfer(&c, 0, out, &size) && fake_io_calls == 2 &&
                 c.diagnostics[0].zlp_failures == 1, "failed OUT terminator is not replayed");

    memset(&c.diagnostics[1], 0, sizeof(c.diagnostics[1]));
    reset_fake();
    fake_pending = 1;
    fake_keep_status_on_abort = 1;
    fake_status = 0x02000005U;
    fake_actual = 1024;
    args.size = sizeof(args.data);
    require_test(pthread_create(&thread, NULL, read_transfer, &args) == 0, "start read racing cancellation");
    pthread_mutex_lock(&fake_mutex);
    while (!fake_submitted)
        pthread_cond_wait(&fake_condition, &fake_mutex);
    pthread_mutex_unlock(&fake_mutex);
    capture_cancel(&c, 1);
    require_test(pthread_join(thread, NULL) == 0 && !args.result && c.diagnostics[1].failures == 0 &&
                 c.diagnostics[1].interruptions == 1 && c.diagnostics[1].bytes_actual == 1024,
                 "failure racing clean shutdown is outcome-unknown and retains byte count");
    usb_transfer_lifecycle_destroy(&c.lifecycle);
    require_test(!usb_transfer_lifecycle_init(&c.lifecycle), "reinitialize lifecycle");

    memset(&c.diagnostics[1], 0, sizeof(c.diagnostics[1]));
    reset_fake();
    fake_pending = 1;
    args.size = sizeof(args.data);
    require_test(pthread_create(&thread, NULL, read_transfer, &args) == 0, "start pending read");
    pthread_mutex_lock(&fake_mutex);
    while (!fake_submitted)
        pthread_cond_wait(&fake_condition, &fake_mutex);
    pthread_mutex_unlock(&fake_mutex);
    capture_cancel(&c, 1);
    require_test(pthread_join(thread, NULL) == 0, "join cancelled read");
    require_test(!args.result && fake_aborts == 1 && c.diagnostics[1].failures == 0 &&
                 c.diagnostics[1].interruptions == 1,
                 "shutdown abort is not counted as a transport failure or repeated");
    usb_transfer_lifecycle_destroy(&c.lifecycle);

    memset(&c.diagnostics[1], 0, sizeof(c.diagnostics[1]));
    require_test(!usb_transfer_lifecycle_init(&c.lifecycle), "reinitialize lifecycle for removal");
    reset_fake();
    fake_pending = 1;
    args.size = sizeof(args.data);
    require_test(pthread_create(&thread, NULL, read_transfer, &args) == 0, "start read before removal");
    pthread_mutex_lock(&fake_mutex);
    while (!fake_submitted)
        pthread_cond_wait(&fake_condition, &fake_mutex);
    pthread_mutex_unlock(&fake_mutex);
    capture_cancel(&c, 0);
    require_test(pthread_join(thread, NULL) == 0 && !args.result && c.diagnostics[1].failures == 1 &&
                 c.diagnostics[1].interruptions == 0, "removal cancellation remains a failure");
    usb_transfer_lifecycle_destroy(&c.lifecycle);
    pthread_mutex_destroy(&c.diagnostics_mutex);

    child = fork();
    require_test(child >= 0, "fork callback-loss test");
    if (!child) {
        _Uint32t transfer_status, actual;
        int completion_rc;
        reset_fake();
        fake_pending = 1;
        fake_abort_no_callback = 1;
        bulk_transfer_t(&urb, &pipe, dma, sizeof(dma), 1, &transfer_status, &actual, &completion_rc, 1, 0, 0, 0, 0);
        _exit(1);
    }
    require_test(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 6,
                 "unconfirmed abort exits without releasing the callback context");
    test_transport_open_cleanup();
    test_owned_switch();
    test_competing_device();
    test_owner_entrypoint();
    test_owned_recovery();
    test_prepare_failures();
    puts("USB_CAPTURE_FAILURES_OK");
    return 0;
}
