/* nbt_android_auto: USB/AOA entry point for the Android Auto session.
 * native_service calls it as --connect-wired or --capture-video <bus> <device> (the live session, built
 * with -DNBT_AA_CAPTURE, see aa_video_capture.cpp).
 * Control-transfer implementation adapted from NBT-AAD usb_direct.cpp.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 * Required Notice: Copyright (c) 2026 nanaisu - NBT-AAD (https://github.com/Sq00ky/Supra-iDrive6-Android-Auto)
 * --query sends GET_PROTOCOL only. --switch-aa also sends identity + START once.
 * --version sends one AA version request and reads its response, without TLS.
 * --tls-inspect adds one fresh ClientHello, records the public server flight,
 * then closes. It never completes TLS or sends AUTH_COMPLETE/application data.
 * No SET_AUDIO_MODE, reset, configuration change, driver stop or retry.
 * --reset (2026-11-12) is the one exception: usbd_reset_device() on the given device, the software version of pulling
 * the cable (native_service after a failed attempt). The phone's identity: NBT_PHONE_ID, or the accessory ids when
 * NBT_RESET_AOA=1. usbd_reset_device is looked up at run time, so an io-usb without it only fails the reset.
 */
#include <sys/usbdi.h>
#include <sys/select.h>
#include <pthread.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <dlfcn.h>
#include "usb_wait.h"
#include "usb_capture_transport.h"
#include "aoa_reenumeration.h"
#ifdef NBT_AA_CAPTURE
#include "aa_video_capture.h"
#include "wired_recovery.h"
#endif
#ifdef NBT_AA_TLS_HANDSHAKE
#include "tls_usb_probe.h"
struct tls_usb_context {
    struct usbd_urb* urb;
    struct usbd_pipe *input, *output;
    unsigned char* dma;
};
#endif

static int window_active(void) {
    static const char* const paths[] = {
        "/opt/mm/bin/aoap-switch", "/fs/sda0/opt/mm/bin/aoap-switch",
        "/opt/mm/bin/devc-serusb-aoap", "/fs/sda0/opt/mm/bin/devc-serusb-aoap"
    };   /* the paths accessory_window always covers (io-fs-media no longer: car 2026-11-12, Bluetooth audio) */
    unsigned i, covered = 0;
    if (geteuid() != 0) return 0;
    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        int fd = open(paths[i], O_RDONLY);
        if (fd >= 0) { close(fd); return 0; }
        if (errno == ENOENT) continue;   /* accessory_window skips paths that do not exist on this NBT */
        if (errno != EACCES) return 0;
        ++covered;
    }
    return covered > 0;
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static usbd_device_instance_t selected;
static unsigned target_bus, target_device, found, gone;
static unsigned observe_accessories, competing_device;
#ifdef NBT_AA_CAPTURE
static unsigned normal_transition, transition_armed, transition_seen, transition_present;
static usbd_device_instance_t transition_device;
static volatile sig_atomic_t initial_stop;
static void stop_initial(int sig) { initial_stop = sig; nbt_video_capture_request_stop(); }
static int capture_cancelled(void) { return initial_stop || nbt_video_capture_stopped(); }
#endif
static long long removed_at_ms = -1;
static unsigned target_vendor = 0x22d9, target_product = 0x2764;
static const char* const identity[] = {
    "Android", "Android Auto", "Android Auto", "2.0.1", "", "NBT-AA-TEST"
};
static long long monotonic_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != EOK) return -1;
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static int eligible_device(const usbd_device_instance_t* d) {
    const unsigned cls = d->ident.dclass;
    return d->ident.vendor && d->ident.device && d->ident.vendor != 0x2239 && d->ident.vendor != 0x05ac &&
           cls != 0x01 && cls != 0x02 && cls != 0x03 && cls != 0x08 && cls != 0x09 && cls != 0x0e;
}
static void inserted(struct usbd_connection* c, usbd_device_instance_t* d) {
    (void)c;
    if (d->iface != 0) return;
    pthread_mutex_lock(&lock);
    if (d->path == target_bus && d->devno == target_device &&
        d->ident.vendor == target_vendor && d->ident.device == target_product) {
        if (!found) selected = *d;
        ++found;
    } else if (observe_accessories && d->ident.vendor == 0x18d1 &&
               (d->ident.device == 0x2d00 || d->ident.device == 0x2d01)) {
#ifdef NBT_AA_CAPTURE
        if (normal_transition && transition_armed && !transition_seen) {
            transition_device = *d;
            transition_seen = transition_present = 1;
        } else
#endif
        competing_device = 1;
    } else if (observe_accessories && eligible_device(d)) {
        competing_device = 1;
    }
    pthread_mutex_unlock(&lock);
}
static void removed(struct usbd_connection* c, usbd_device_instance_t* d) {
    (void)c;
    pthread_mutex_lock(&lock);
#ifdef NBT_AA_CAPTURE
    if (normal_transition && transition_present && d->path == transition_device.path &&
        d->devno == transition_device.devno && d->generation == transition_device.generation) {
        transition_present = 0;
        competing_device = 1;
    }
#endif
    if (found && !gone && d->path == selected.path && d->devno == selected.devno &&
        d->generation == selected.generation) {
        gone = 1;
        removed_at_ms = monotonic_ms();
    }
    pthread_mutex_unlock(&lock);
}
static int target_available(void) {
    int available;
    pthread_mutex_lock(&lock);
    available = found == 1 && !gone && !competing_device;
    pthread_mutex_unlock(&lock);
    return available;
}
static int removal_selftest(void) {
    usbd_device_instance_t first, replacement;
    memset(&first, 0, sizeof(first));
    first.path = target_bus = 1;
    first.devno = target_device = 3;
    first.ident.vendor = target_vendor;
    first.ident.device = target_product;
    first.generation = 1;
    replacement = first;
    replacement.generation = 2;
    inserted(NULL, &first);
    inserted(NULL, &replacement);
    removed(NULL, &replacement);
    if (found != 2 || gone || removed_at_ms != -1) return 0;
    removed(NULL, &first);
    return gone && removed_at_ms >= 0;
}
static int number(const char* text) {
    char* end; long n;
    if (!*text) return -1;
    for (end = (char*)text; *end; ++end) if (*end < '0' || *end > '9') return -1;
    errno = 0; n = strtol(text, &end, 10);
    return errno || *end || n < 0 || n > 127 ? -1 : (int)n;
}
static int request(struct usbd_urb* urb, struct usbd_pipe* pipe, void* buffer,
                   unsigned request_id, unsigned index, unsigned size, int input,
                   _Uint32t* actual, _Uint32t* result_status) {
    _Uint32t status = 0;
    int rc, status_rc;
    *actual = 0;
    if (result_status) *result_status = 0;
    rc = usbd_setup_vendor(urb, input ? URB_DIR_IN | URB_SHORT_XFER_OK : size ? URB_DIR_OUT : URB_DIR_NONE,
        request_id, USB_TYPE_VENDOR | USB_RECIPIENT_DEVICE |
        (input ? USB_DIRECTION_HOST : USB_DIRECTION_DEVICE), 0, index, size ? buffer : NULL, size);
    if (rc != EOK) {
        printf("AOA_REQUEST_SETUP_FAILED id=%u index=%u result=%d\n", request_id, index, rc);
        return 0;
    }
    rc = usbd_io(urb, pipe, NULL, NULL, 1000);
    status_rc = usbd_urb_status(urb, &status, actual);
    if (result_status) *result_status = rc == EOK && status_rc == EOK ? status : 0;
    printf("AOA_REQUEST id=%u index=%u result=%d status=%08x bytes=%u\n",
           request_id, index, rc, (unsigned)status, (unsigned)*actual);
    return rc == EOK && status_rc == EOK && (status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP;
}
static int identity_request(struct usbd_urb* urb, struct usbd_pipe* pipe, void* buffer,
                            unsigned index, unsigned size) {
    _Uint32t actual;
    if (request(urb, pipe, buffer, 52, index, size, 0, &actual, NULL) && actual == size)
        return 1;
    printf("AOA_IDENTITY_WRITE_FAILED index=%u expected=%u actual=%u\n", index, size, (unsigned)actual);
    return 0;
}
enum aoa_mode { AOA_DIAGNOSTIC, AOA_RECOVERY, AOA_INITIAL };
static int aoa_start(struct usbd_urb* urb, struct usbd_pipe* pipe, unsigned char* buffer, enum aoa_mode mode) {
    _Uint32t actual, request_status;
    unsigned protocol, i;
    int result = 3;
    if (!target_available()) return result;
    if (!request(urb, pipe, buffer, 51, 0, 2, 1, &actual, &request_status) || actual != 2) {
        if (request_status == 0x02000004U ||
            ((request_status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP && actual != 2))
            result = AOA_EXIT_UNSUPPORTED;
        return result;
    }
    protocol = buffer[0] | (buffer[1] << 8);
    if (protocol != 1 && protocol != 2) {
        puts("AOA_PROTOCOL_UNSUPPORTED");
        return AOA_EXIT_UNSUPPORTED;
    }
    printf("AOA_PROTOCOL_OK version=%u identity=%04x:%04x bus=%u device=%u\n", protocol, target_vendor, target_product,
           target_bus, target_device);
    for (i = 0; i < 6; ++i) {
        size_t size = strlen(identity[i]) + 1;
#ifdef NBT_AA_CAPTURE
        if (mode != AOA_DIAGNOSTIC && capture_cancelled()) return 3;
#else
        (void)mode;
#endif
        if (!target_available()) return 3;
        memcpy(buffer, identity[i], size);
        if (!identity_request(urb, pipe, buffer, i, size)) return 3;
    }
#ifdef NBT_AA_CAPTURE
    if (mode != AOA_DIAGNOSTIC && capture_cancelled()) return 3;
    if (mode == AOA_INITIAL) {
        int permitted;
        pthread_mutex_lock(&lock);
        permitted = found == 1 && !gone && !competing_device && normal_transition;
        if (permitted) transition_armed = 1;
        pthread_mutex_unlock(&lock);
        if (!permitted) return 3;
    }
#endif
    if (!target_available()) return 3;
    result = request(urb, pipe, buffer, 53, 0, 0, 0, &actual, NULL)
        ? AOA_EXIT_STARTED : AOA_EXIT_START_UNKNOWN;
    puts(result ? "AOA_START_OUTCOME_UNKNOWN_INSPECT_USB_NO_RETRY" : "AOA_START_SENT_INSPECT_USB");
    return result;
}
static int version_response(const unsigned char* b, unsigned n, int verbose) {
    unsigned size, major, minor, status;
    if (n < 12 || b[0] != 0 || b[1] != 3 || b[4] != 0 || b[5] != 2) return 0;
    size = (b[2] << 8) | b[3];
    if (size < 8 || size > n - 4) return 0;
    major = (b[6] << 8) | b[7]; minor = (b[8] << 8) | b[9]; status = (b[10] << 8) | b[11];
    if (verbose) printf("AA_VERSION_RESPONSE major=%u minor=%u status=%u\n", major, minor, status);
    return major == 1 && status == 0;
}
static void* signal_test_completion(void* context) {
    struct usb_wait* wait = (struct usb_wait*)context;
    usleep(10000);
    usb_wait_signal(wait);
    return NULL;
}
#ifdef NBT_AA_CAPTURE
static unsigned removal_snapshot(void* context, long long* at_ms) {
    unsigned seen;
    (void)context;
    pthread_mutex_lock(&lock);
    seen = gone;
    *at_ms = removed_at_ms;
    pthread_mutex_unlock(&lock);
    return seen;
}
#endif
static int completion_selftest(void) {
    struct usb_wait wait;
    pthread_t thread;
    int ok;
    if (usb_wait_init(&wait)) return 0;
    ok = !usb_wait_await(&wait, 5);
    if (pthread_create(&thread, NULL, signal_test_completion, &wait) != 0) {
        usb_wait_destroy(&wait);
        return 0;
    }
    ok = usb_wait_await(&wait, 1000) == 1 && ok;
    pthread_join(thread, NULL);
    ok = usb_wait_await(&wait, 5) == 1 && ok; /* Completion arrived before waiting. */
    usb_wait_destroy(&wait);
    return ok;
}
#ifdef NBT_AA_TLS_HANDSHAKE
static int tls_transfer(void* context, int input, unsigned char* data, unsigned* size) {
    struct tls_usb_context* c = (struct tls_usb_context*)context;
    _Uint32t status, actual;
    int rc;
    if (*size > 65536) return 0;
    if (!input) memcpy(c->dma,data,*size);
    rc=usb_bulk_transfer(c->urb,input ? c->input : c->output,c->dma,*size,input,&status,&actual);
    printf("AA_TLS_USB direction=%s result=%d status=%08x bytes=%u\n",input ? "in" : "out",rc,(unsigned)status,(unsigned)actual);
    if (rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP || actual>*size) return 0;
    if (input) memcpy(data,c->dma,actual);
    *size=actual; return 1;
}
#endif
static unsigned char hello[4096];
static unsigned hello_size;
static int valid_hello(const unsigned char* b, unsigned n) {
    unsigned record, handshake;
    if (n < 44 || n > sizeof(hello) || b[0] != 22 || b[1] != 3 || b[2] > 3 || b[5] != 1) return 0;
    record = (b[3] << 8) | b[4];
    handshake = (b[6] << 16) | (b[7] << 8) | b[8];
    return record == n - 5 && handshake == n - 9 && b[9] == 3 && b[10] == 3;
}
static int load_hello(void) {
    const char* path = getenv("NBT_AA_CLIENT_HELLO");
    FILE* f;
    int extra;
    if (!path || !(f = fopen(path, "rb"))) return 0;
    hello_size = fread(hello, 1, sizeof(hello), f);
    extra = fgetc(f);
    if (ferror(f)) { fclose(f); return 0; }
    fclose(f);
    return extra == EOF && valid_hello(hello, hello_size);
}
static int tls_inspect(struct usbd_urb* urb, struct usbd_pipe* input,
                       struct usbd_pipe* output, unsigned char* buffer) {
    _Uint32t status, actual;
    unsigned n, i, total = 0;
    int rc;
    buffer[0] = 0; buffer[1] = 3;
    buffer[2] = (hello_size + 2) >> 8; buffer[3] = (hello_size + 2) & 255;
    buffer[4] = 0; buffer[5] = 3;
    memcpy(buffer + 6, hello, hello_size);
    rc = usb_bulk_transfer(urb, output, buffer, hello_size + 6, 0, &status, &actual);
    printf("AA_TLS_HELLO_WRITE result=%d status=%08x bytes=%u\n", rc, (unsigned)status, (unsigned)actual);
    if (rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP || actual != hello_size + 6) return 3;
    /* Collect at most 64 KiB / eight transfers, with the existing two-second
       USB timeout and process alarm. A timeout after data ends capture only;
       it is not a successful handshake. Never resend the ClientHello. */
    for (n = 0; n < 8 && total < 65536; ++n) {
        rc = usb_bulk_transfer(urb, input, buffer, 65536 - total, 1, &status, &actual);
        printf("AA_TLS_FLIGHT_READ result=%d status=%08x bytes=%u\n", rc, (unsigned)status, (unsigned)actual);
        if (rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP) break;
        if (!actual || actual > 65536 - total) break;
        printf("AA_TLS_PUBLIC_FLIGHT_HEX=");
        for (i = 0; i < actual; ++i) printf("%02x", buffer[i]);
        putchar('\n'); total += actual;
    }
    printf("AA_TLS_CAPTURE_END bytes=%u authenticated=0 no_auth_complete=1 no_projection=1\n", total);
    return total ? 0 : 3;
}
static int version_probe(struct usbd_device* device, const usbd_device_instance_t* instance, int inspect_tls, unsigned attempt,
                         char* terminal, int* stable_ready) {
    struct usbd_desc_node *iface = NULL, *ep = NULL;
    usbd_descriptors_t *ed, *bin = NULL, *bout = NULL;
    struct usbd_pipe *input = NULL, *output = NULL;
    struct usbd_urb* urb = NULL;
    unsigned char* buffer = NULL;
    const unsigned char version[] = {0, 3, 0, 8, 0, 1, 0, 1, 0, 7, 0, 0};
    _Uint32t status, actual;
    int i, rc, result = 3;
#ifndef NBT_AA_CAPTURE
    (void)attempt;
    (void)terminal;
    (void)stable_ready;
#else
    if (inspect_tls == 4) {
        struct capture_usb c;
        const char* small_rx = getenv("NBT_AA_USB_RX_16K");
        unsigned read_size = small_rx && !strcmp(small_rx, "1") ? 16384U : NBT_CAPTURE_MAX_TRANSFER;
        int opened = capture_usb_open(&c, device, instance, read_size, attempt, removal_snapshot, NULL);
        if (opened == 1) {
            long long removal_ms;
            unsigned removal_seen;
            result = nbt_video_capture_run(capture_transfer, capture_cancel, capture_stop_requested, capture_snapshot,
                                           &c, getenv("NBT_AA_CAPTURE_PREFIX"), read_size, terminal, stable_ready);
            capture_diagnostics(&c, "SUMMARY");
            removal_seen = removal_snapshot(NULL, &removal_ms);
            if (terminal && (*terminal == NBT_CAPTURE_END_TRANSPORT || *terminal == NBT_CAPTURE_END_TIMEOUT)) {
                if (c.stale_device) *terminal = NBT_CAPTURE_END_USB_STALE;
                else if (c.timed_out) *terminal = NBT_CAPTURE_END_TIMEOUT;
            }
            printf("AA_USB_CAPTURE_STOP session=%s attempt=%u uptime_ms=%lld removal_seen=%u removal_ms=%lld result=%d event=%c\n",
                   usb_transport_session_id(), attempt, monotonic_ms(), removal_seen, removal_ms, result,
                   terminal && *terminal ? *terminal : '-');
            capture_usb_close(&c);
        } else if (opened == CAPTURE_USB_OPEN_STALE && terminal) {
            *terminal = NBT_CAPTURE_END_USB_STALE;
        } else if (!opened && terminal) {
            *terminal = NBT_CAPTURE_END_TRANSPORT;
        }
        return result;
    }
#endif
    do {
        if (!usbd_interface_descriptor(device, instance->config, instance->iface, instance->alternate, &iface)) break;
        for (i = 0; (ed = usbd_parse_descriptors(device, iface, USB_DESC_ENDPOINT, i, &ep)); ++i) {
            if ((ed->endpoint.bmAttributes & 3) != USB_ATTRIB_BULK) continue;
            if (ed->endpoint.bEndpointAddress & USB_ENDPOINT_IN) bin = ed; else bout = ed;
        }
        if (!bin || !bout) break;
        if (usbd_open_pipe(device, bin, &input) != EOK) {
            input = NULL;
            break;
        }
        if (usbd_open_pipe(device, bout, &output) != EOK) {
            output = NULL;
            break;
        }
        urb = usbd_alloc_urb(NULL); buffer = (unsigned char*)usbd_alloc(65536);
        if (!urb || !buffer) break;
        memcpy(buffer, version, sizeof(version));
        rc = usb_bulk_transfer(urb, output, buffer, sizeof(version), 0, &status, &actual);
        printf("AA_VERSION_WRITE result=%d status=%08x bytes=%u\n", rc, (unsigned)status, (unsigned)actual);
        if (rc != EOK || (status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP || actual != sizeof(version)) break;
        rc = usb_bulk_transfer(urb, input, buffer, 65536, 1, &status, &actual);
        printf("AA_VERSION_READ result=%d status=%08x bytes=%u\n", rc, (unsigned)status, (unsigned)actual);
        if (rc == EOK && (status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP && actual <= 65536 &&
            version_response(buffer, actual, 1)) {
            puts("AA_USB_VERSION_OK no_tls_no_projection=1"); result = 0;
            if (inspect_tls == 1) result = tls_inspect(urb, input, output, buffer);
#ifdef NBT_AA_TLS_HANDSHAKE
            if (inspect_tls >= 2) {
                struct tls_usb_context c;
                c.urb=urb; c.input=input; c.output=output; c.dma=buffer;
                result=nbt_tls_probe_run(tls_transfer,&c,inspect_tls == 3);
            }
#endif
        }
    } while (0);
    if (urb) usbd_free_urb(urb);
    if (buffer) usbd_free(buffer);
    if (input) usbd_close_pipe(input);
    if (output) usbd_close_pipe(output);
    return result;
}

#ifdef NBT_AA_CAPTURE
struct wired_session {
    struct usbd_device* device;
    const usbd_device_instance_t* instance;
    int event_fd;
    unsigned attempt;
};

static char wired_guard(void* context) {
    int removed, ambiguous;
    (void)context;
    if (capture_cancelled()) return NBT_CAPTURE_END_CANCELLED;
    pthread_mutex_lock(&lock);
    removed = gone;
    ambiguous = found != 1 || competing_device;
    pthread_mutex_unlock(&lock);
    if (removed) return NBT_CAPTURE_END_REMOVED;
    return ambiguous ? NBT_CAPTURE_END_UNKNOWN : 0;
}

static int wired_notify(void* context, char event) {
    struct wired_session* s = (struct wired_session*)context;
    ssize_t n;
    if (s->event_fd < 0) return 1;
    do { n = write(s->event_fd, &event, 1); } while (n < 0 && errno == EINTR);
    if (n == 1) return 1;
    printf("AA_CAPTURE_EVENT_ERROR event=%c errno=%d\n", event, errno);
    return 0;
}

static int wired_session_run(void* context, char* terminal, int* stable_ready) {
    struct wired_session* s = (struct wired_session*)context;
    *terminal = wired_guard(context);
    if (*terminal) return 3;
    *terminal = NBT_CAPTURE_END_UNKNOWN;
    return version_probe(s->device, s->instance, 4, ++s->attempt, terminal, stable_ready);
}

static enum wired_action_result wired_action(void* context, int step) {
    struct wired_session* s = (struct wired_session*)context;
    if (wired_guard(context)) return WIRED_ACTION_FAILED;
    if (step == 0) {
        struct usbd_desc_node* node = NULL;
        usbd_descriptors_t* descriptor;
        struct usbd_pipe* pipe = NULL;
        struct usbd_urb* urb = NULL;
        unsigned char* buffer = NULL;
        int outcome = 3;
        int rc;
        alarm(10);
        descriptor = usbd_parse_descriptors(s->device, NULL, USB_DESC_DEVICE, 0, &node);
        rc = descriptor ? usbd_open_pipe(s->device, descriptor, &pipe) : -1;
        if (rc == EOK) {
            urb = usbd_alloc_urb(NULL);
            buffer = (unsigned char*)usbd_alloc(256);
            if (urb && buffer && !wired_guard(context))
                outcome = aoa_start(urb, pipe, buffer, AOA_RECOVERY);
        } else pipe = NULL;
        if (urb) usbd_free_urb(urb);
        if (buffer) usbd_free(buffer);
        if (pipe) usbd_close_pipe(pipe);
        alarm(0);
        printf("AA_USB_RECOVERY session=%s attempt=%u step=reswitch outcome=%d pipe_rc=%d\n",
               usb_transport_session_id(), s->attempt, outcome, rc);
        if (rc == ENODEV || outcome == AOA_EXIT_START_UNKNOWN) return WIRED_ACTION_REENUMERATE;
        return outcome == AOA_EXIT_STARTED ? WIRED_ACTION_COMPLETED : WIRED_ACTION_FAILED;
    } else {
        void* self = dlopen(NULL, RTLD_NOW);
        int (*reset_device)(struct usbd_device*) =
            self ? (int (*)(struct usbd_device*))dlsym(self, "usbd_reset_device") : NULL;
        int rc;
        if (!reset_device) {
            printf("AA_USB_RECOVERY session=%s attempt=%u step=reset unavailable\n",
                   usb_transport_session_id(), s->attempt);
            if (self) dlclose(self);
            return WIRED_ACTION_FAILED;
        }
        if (wired_guard(context)) {
            if (self) dlclose(self);
            return WIRED_ACTION_FAILED;
        }
        alarm(10);
        rc = reset_device(s->device);
        alarm(0);
        printf("AA_USB_RECOVERY session=%s attempt=%u step=reset rc=%d\n", usb_transport_session_id(), s->attempt, rc);
        if (self) dlclose(self);
        if (rc == ENODEV) return WIRED_ACTION_REENUMERATE;
        return rc == EOK ? WIRED_ACTION_COMPLETED : WIRED_ACTION_FAILED;
    }
}

static char wired_observe(void* context) {
    const long long start = monotonic_ms();
    if (start < 0) return NBT_CAPTURE_END_UNKNOWN;
    for (;;) {
        const char interrupted = wired_guard(context);
        const long long now = monotonic_ms();
        if (interrupted) return interrupted;
        if (now < start) return NBT_CAPTURE_END_UNKNOWN;
        if (now - start >= NBT_USB_RECOVERY_OBSERVE_MS) return 0;
        usleep(50000);
    }
}

static char wired_prepare(void* context) {
    struct wired_session* s = (struct wired_session*)context;
    long long start;
    char interrupted = wired_guard(context);
    if (interrupted) return interrupted;
    if (s->event_fd < 0) return 0;
    if (s->event_fd >= FD_SETSIZE || !wired_notify(context, NBT_CAPTURE_PREPARE))
        return NBT_CAPTURE_END_UNKNOWN;
    start = monotonic_ms();
    if (start < 0) return NBT_CAPTURE_END_UNKNOWN;
    for (;;) {
        fd_set readfds;
        struct timeval timeout = {0, 200000};
        interrupted = wired_guard(context);
        const long long now = monotonic_ms();
        int rc;
        char reply;
        ssize_t n;
        if (interrupted) return interrupted;
        if (now < start || now - start >= 30000) return NBT_CAPTURE_END_UNKNOWN;
        FD_ZERO(&readfds);
        FD_SET(s->event_fd, &readfds);
        rc = select(s->event_fd + 1, &readfds, NULL, NULL, &timeout);
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0) return NBT_CAPTURE_END_UNKNOWN;
        if (!rc) continue;
        do { n = read(s->event_fd, &reply, 1); } while (n < 0 && errno == EINTR);
        if (n != 1 || reply != 'A') return NBT_CAPTURE_END_UNKNOWN;
        return wired_guard(context);
    }
}

static int wired_event_fd(void) {
    const char* text = getenv("NBT_AA_READY_FD");
    char* end = NULL;
    long fd;
    if (!text) return -1;
    errno = 0;
    fd = strtol(text, &end, 10);
    if (errno || !*text || *end || fd < 3 || fd > 0x7fffffffL || fcntl((int)fd, F_GETFD) < 0)
        return -2;
    return (int)fd;
}

static char wired_switch_and_attach(struct usbd_connection* connection, struct usbd_device** device,
                                    usbd_device_instance_t* instance) {
    struct usbd_desc_node* node = NULL;
    usbd_descriptors_t* descriptor;
    struct usbd_pipe* pipe = NULL;
    struct usbd_urb* urb = NULL;
    unsigned char* buffer = NULL;
    int outcome = 3;
    long long start;
    char result = wired_guard(NULL);
    if (result) return result;
    descriptor = usbd_parse_descriptors(*device, NULL, USB_DESC_DEVICE, 0, &node);
    if (!descriptor || usbd_open_pipe(*device, descriptor, &pipe) != EOK) {
        pipe = NULL;
        return NBT_CAPTURE_END_TRANSPORT;
    }
    urb = usbd_alloc_urb(NULL);
    buffer = (unsigned char*)usbd_alloc(256);
    if (urb && buffer) outcome = aoa_start(urb, pipe, buffer, AOA_INITIAL);
    if (urb) usbd_free_urb(urb);
    if (buffer) usbd_free(buffer);
    usbd_close_pipe(pipe);
    if (capture_cancelled()) return NBT_CAPTURE_END_CANCELLED;
    if (outcome == AOA_EXIT_UNSUPPORTED) {
        char interrupted = wired_guard(NULL);
        return interrupted ? interrupted : NBT_CAPTURE_END_UNSUPPORTED;
    }
    if (outcome != AOA_EXIT_STARTED && outcome != AOA_EXIT_START_UNKNOWN) {
        char interrupted = wired_guard(NULL);
        return interrupted ? interrupted : NBT_CAPTURE_END_TRANSPORT;
    }
    {
        struct usbd_device* old = *device;
        int rc;
        *device = NULL;
        rc = usbd_detach(old);
        if (rc != EOK) {
            printf("AOA_NORMAL_DETACH_FAILED code=%d\n", rc);
            return NBT_CAPTURE_END_UNKNOWN;
        }
    }
    start = monotonic_ms();
    if (start < 0) return NBT_CAPTURE_END_UNKNOWN;
    for (;;) {
        long long now = monotonic_ms();
        int ready, ambiguous, removed;
        if (capture_cancelled()) return NBT_CAPTURE_END_CANCELLED;
        if (now < start) return NBT_CAPTURE_END_UNKNOWN;
        pthread_mutex_lock(&lock);
        ambiguous = competing_device || found != 1;
        removed = gone;
        ready = !ambiguous && now - start < 10000 && removed && transition_seen && transition_present;
        if (ready) {
            selected = transition_device;
            *instance = selected;
            target_bus = selected.path;
            target_device = selected.devno;
            target_vendor = selected.ident.vendor;
            target_product = selected.ident.device;
            gone = 0;
            removed_at_ms = -1;
            normal_transition = transition_armed = 0;
        }
        pthread_mutex_unlock(&lock);
        if (ambiguous) return NBT_CAPTURE_END_UNKNOWN;
        if (now - start >= 10000) return removed ? NBT_CAPTURE_END_REMOVED : NBT_CAPTURE_END_TIMEOUT;
        if (ready) {
            int rc = usbd_attach(connection, instance, 0, device);
            if (rc != EOK) {
                *device = NULL;
                printf("AOA_ACCESSORY_ATTACH_FAILED code=%d\n", rc);
                return NBT_CAPTURE_END_TRANSPORT;
            }
            result = wired_guard(NULL);
            return result;
        }
        usleep(50000);
    }
}

static int wired_capture(struct usbd_device* device, const usbd_device_instance_t* instance) {
    static const struct wired_recovery_ops ops = {
        wired_session_run, wired_action, wired_guard, wired_observe, wired_notify, wired_prepare
    };
    struct wired_session session;
    char terminal = NBT_CAPTURE_END_UNKNOWN;
    int fd = wired_event_fd();
    int result;
    if (fd == -2) return 3;
    session.device = device;
    session.instance = instance;
    session.event_fd = fd;
    session.attempt = 0;
    signal(SIGPIPE, SIG_IGN);
    if (getenv("NBT_AA_LIVE_FIFO"))
        result = wired_recovery_run(&ops, &session, &terminal);
    else {
        int stable = 0;
        result = wired_session_run(&session, &terminal, &stable);
    }
    if (!wired_notify(&session, terminal)) result = 3;
    if (session.event_fd >= 0) close(session.event_fd);
    return result;
}
#endif

int main(int argc, char** argv) {
    usbd_connect_parm_t params;
    usbd_funcs_t callbacks;
    usbd_device_ident_t ident;
    struct usbd_connection* connection = NULL;
    struct usbd_device* device = NULL;
    struct usbd_pipe* pipe = NULL;
    struct usbd_urb* urb = NULL;
    struct usbd_desc_node* node = NULL;
    usbd_descriptors_t* descriptor;
    unsigned char* buffer = NULL;
    usbd_device_instance_t instance;
    _Uint32t actual, request_status;
    int bus, dev, switching, versioning = 0, inspecting = 0, resetting = 0, rc, result = 3;
#ifdef NBT_AA_CAPTURE
    int capture_entered = 0;
    char initial_terminal = NBT_CAPTURE_END_UNKNOWN;
#endif
    unsigned matches, removed_already, ambiguous, protocol;
#ifdef NBT_AA_TLS_HANDSHAKE
    if (argc == 2 && !strcmp(argv[1], "--tls-preflight")) {
        alarm(20);
        rc=nbt_tls_probe_init(); nbt_tls_probe_free();
        puts(rc ? "AA_TLS_PREFLIGHT_OK no_usb=1" : "AA_TLS_PREFLIGHT_FAILED no_usb=1");
        return rc ? 0 : 2;
    }
#endif
    if (argc == 2 && !strcmp(argv[1], "--selftest")) {
        unsigned char b[] = {0, 3, 0, 8, 0, 2, 0, 1, 0, 7, 0, 0}; unsigned n;
        for (n = 0; n < sizeof(b); ++n) if (version_response(b, n, 0)) return 1;
        if (!version_response(b, sizeof(b), 0)) return 1;
        b[11] = 1; if (version_response(b, sizeof(b), 0)) return 1; b[11] = 0;
        b[7] = 2; if (version_response(b, sizeof(b), 0)) return 1; b[7] = 1;
        b[3] = 9; if (version_response(b, sizeof(b), 0)) return 1;
        if (!completion_selftest() || !removal_selftest()) return 1;
        memset(hello, 0, 44); hello[0] = 22; hello[1] = 3; hello[2] = 1;
        hello[4] = 39; hello[5] = 1; hello[8] = 35; hello[9] = 3; hello[10] = 3;
        if (!valid_hello(hello, 44) || valid_hello(hello, 43)) return 1;
        hello[5] = 2; if (valid_hello(hello, 44)) return 1;
        puts("AA_VERSION_PARSER_OK truncated refused incompatible oversized completion-wait timeout removal-generation");
        return 0;
    }
    if (argc != 4 || ((switching = !strcmp(argv[1], "--switch-aa")) == 0 &&
#ifdef NBT_AA_CAPTURE
        (inspecting = !strcmp(argv[1], "--connect-wired") ? 5 : 0) == 0 &&
        (inspecting = !strcmp(argv[1], "--capture-video") ? 4 : 0) == 0 &&
#endif
#ifdef NBT_AA_TLS_HANDSHAKE
        (inspecting = !strcmp(argv[1], "--discover") ? 3 : 0) == 0 &&
        (inspecting = !strcmp(argv[1], "--tls-handshake") ? 2 : 0) == 0 &&
#endif
        (inspecting = !strcmp(argv[1], "--tls-inspect")) == 0 &&
        (versioning = !strcmp(argv[1], "--version")) == 0 && (resetting = !strcmp(argv[1], "--reset")) == 0 &&
        strcmp(argv[1], "--query")) ||
        (bus = number(argv[2])) < 0 || (dev = number(argv[3])) < 1) {
        fputs("Usage: nbt_android_auto --query|--switch-aa|--connect-wired|--capture-video|--version|--tls-inspect|--reset bus device\n", stderr); return 2;
    }
    alarm(inspecting>=4 ? (getenv("NBT_AA_LIVE_FIFO") ? 0 : 75) : 20); setvbuf(stdout, NULL, _IOLBF, 0);
#ifdef NBT_AA_CAPTURE
    if (inspecting >= 4) {
        struct wired_session pending;
        signal(SIGPIPE, SIG_IGN);
        signal(SIGTERM, stop_initial);
        signal(SIGINT, stop_initial);
        pending.device = NULL;
        pending.instance = NULL;
        pending.event_fd = wired_event_fd();
        if (pending.event_fd == -2) {
            fputs("AA_CAPTURE_EVENT_ERROR invalid descriptor\n", stderr);
            return 3;
        }
        if (!wired_notify(&pending, NBT_CAPTURE_RECOVERING)) return 3;
    }
#endif
    if ((switching || versioning || inspecting) && !window_active()) {
        puts("AOA_SWITCH_REFUSED_NO_ACCESSORY_WINDOW"); return 3;
    }
    if (inspecting == 1 && !load_hello()) { puts("AA_TLS_INVALID_CLIENT_HELLO"); return 2; }
#ifdef NBT_AA_TLS_HANDSHAKE
    if ((inspecting == 2 || inspecting == 3) && !nbt_tls_probe_init()) return 2;
#endif
    target_bus = bus; target_device = dev;
    /* other phones: NBT_PHONE_ID=vvvv:pppp (the phone's normal USB identity, set by native_service from phones.txt),
     * NBT_AOA_PRODUCT=2d01 when the phone enumerates as accessory+ADB (USB debugging on) */
    {
        const char *id = getenv("NBT_PHONE_ID"), *aoa = getenv("NBT_AOA_PRODUCT");
        unsigned v, p;
        if (id && sscanf(id, "%4x:%4x", &v, &p) == 2 && v && p) { target_vendor = v; target_product = p; }
        if (versioning || (inspecting && inspecting != 5) || (resetting && getenv("NBT_RESET_AOA"))) {
            target_vendor = 0x18d1;
            target_product = aoa && !strcmp(aoa, "2d01") ? 0x2d01 : 0x2d00;
        }
    }
    memset(&params, 0, sizeof(params)); memset(&callbacks, 0, sizeof(callbacks));
    ident.vendor = target_vendor; ident.device = target_product;
#ifdef NBT_AA_CAPTURE
    observe_accessories = inspecting >= 4;
    normal_transition = inspecting == 5;
    if (observe_accessories) ident.vendor = ident.device = USBD_CONNECT_WILDCARD;
#endif
    ident.dclass = ident.subclass = ident.protocol = USBD_CONNECT_WILDCARD;
    callbacks.nentries = _USBDI_NFUNCS; callbacks.insertion = inserted; callbacks.removal = removed;
    params.vusb = USB_VERSION; params.vusbd = USBD_VERSION; params.ident = &ident;
    params.funcs = &callbacks; params.connect_wait = 1;
    do {
        rc = usbd_connect(&params, &connection);
        if (rc != EOK) { printf("AOA_CONNECT_FAILED code=%d\n", rc); break; }
        sleep(1);
        pthread_mutex_lock(&lock);
        matches = found; removed_already = gone; ambiguous = competing_device; instance = selected;
        pthread_mutex_unlock(&lock);
        if (matches != 1 || removed_already || ambiguous) {
            printf("AOA_TARGET_REFUSED matches=%u removed=%u competing=%u expected=%04x:%04x bus=%u device=%u\n",
                   matches, removed_already, ambiguous, target_vendor, target_product, target_bus, target_device); break;
        }
        rc = usbd_attach(connection, &instance, 0, &device);
        if (rc != EOK) { device = NULL; printf("AOA_ATTACH_FAILED code=%d\n", rc); break; }
        if (versioning || inspecting) {
#ifdef NBT_AA_CAPTURE
            if (inspecting == 5) {
                initial_terminal = wired_switch_and_attach(connection, &device, &instance);
                if (initial_terminal) break;
            }
            if (inspecting >= 4) {
                struct wired_session pending;
                pending.device = device;
                pending.instance = &instance;
                pending.event_fd = wired_event_fd();
                if (pending.event_fd == -2) {
                    initial_terminal = NBT_CAPTURE_END_UNKNOWN;
                    break;
                }
                initial_terminal = wired_prepare(&pending);
                if (initial_terminal) break;
                capture_entered = 1;
                result = wired_capture(device, &instance);
                break;
            }
#endif
            result = version_probe(device, &instance, inspecting, 1, NULL, NULL);
            break;
        }
        if (resetting) {
            void* self = dlopen(NULL, RTLD_NOW);
            int (*reset_device)(struct usbd_device*) =
                self ? (int (*)(struct usbd_device*))dlsym(self, "usbd_reset_device") : NULL;
            if (!reset_device) { puts("USB_RESET_UNAVAILABLE"); result = 5; break; }
            rc = reset_device(device);
            printf("USB_RESET rc=%d %04x:%04x bus=%u device=%u\n", rc, target_vendor, target_product, target_bus, target_device);
            result = rc == EOK ? 0 : 5;
            break;
        }
        descriptor = usbd_parse_descriptors(device, NULL, USB_DESC_DEVICE, 0, &node);
        if (!descriptor || usbd_open_pipe(device, descriptor, &pipe) != EOK) { pipe = NULL; break; }
        urb = usbd_alloc_urb(NULL); buffer = (unsigned char*)usbd_alloc(256);
        if (!urb || !buffer) break;
        if (switching) {
            result = aoa_start(urb, pipe, buffer, AOA_DIAGNOSTIC);
            break;
        }
        if (!request(urb, pipe, buffer, 51, 0, 2, 1, &actual, &request_status) || actual != 2) {
            if (request_status == 0x02000004U ||
                ((request_status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP && actual != 2))
                result = AOA_EXIT_UNSUPPORTED;
            break;
        }
        protocol = buffer[0] | (buffer[1] << 8);
        if (protocol != 1 && protocol != 2) {
            puts("AOA_PROTOCOL_UNSUPPORTED"); result = AOA_EXIT_UNSUPPORTED; break;
        }
        printf("AOA_PROTOCOL_OK version=%u identity=%04x:%04x bus=%u device=%u\n", protocol, target_vendor, target_product,
               target_bus, target_device);
        result = 0;
    } while (0);
#ifdef NBT_AA_TLS_HANDSHAKE
    nbt_tls_probe_free();
#endif
    if (urb) usbd_free_urb(urb);
    if (buffer) usbd_free(buffer);
    if (pipe) usbd_close_pipe(pipe);
    if (device) usbd_detach(device);
    if (connection) usbd_disconnect(connection);
#ifdef NBT_AA_CAPTURE
    if (inspecting >= 4 && !capture_entered) {
        struct wired_session session;
        session.device = NULL;
        session.instance = NULL;
        session.event_fd = wired_event_fd();
        if (initial_stop) initial_terminal = NBT_CAPTURE_END_CANCELLED;
        if (session.event_fd >= 0) {
            if (!wired_notify(&session, initial_terminal)) result = 3;
            close(session.event_fd);
        }
    }
#endif
    alarm(0);
    printf("AOA_PROBE_END result=%d\n", result);
    return result;
}
