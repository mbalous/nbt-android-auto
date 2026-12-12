/* QNX USB stream transport for one attached Android Auto accessory.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "usb_capture_transport.h"
#include "usb_wait.h"
#include "usb_zlp_policy.h"
#include "aa_video_capture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>

static long long usb_transport_now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != EOK) return -1;
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

const char* usb_transport_session_id(void)
{
    const char* id = getenv("NBT_AA_VIDEO_SESSION");
    return id && *id ? id : "none";
}

struct completion {
    struct usb_wait wait;
    int rc;
    _Uint32t status, actual;
    void (*observe_callback)(void*, int);
    void* observe_context;
    int input;
};
static void completed(struct usbd_urb* urb, struct usbd_pipe* pipe, void* context) {
    struct completion* c = (struct completion*)context;
    (void)pipe;
    pthread_mutex_lock(&c->wait.mutex);
    c->rc = usbd_urb_status(urb, &c->status, &c->actual);
    if (c->observe_callback)
        c->observe_callback(c->observe_context, c->input);
    usb_wait_done_locked(&c->wait);
    pthread_mutex_unlock(&c->wait.mutex);
}
static int await_completion(struct completion* c, unsigned milliseconds) {
    return usb_wait_await(&c->wait, milliseconds);
}
static int bulk_stopping(void* context) {
    return usb_transfer_is_stopping((struct usb_transfer_lifecycle*)context);
}
static int await_bulk_completion(struct completion* c, unsigned milliseconds,
                                 struct usb_transfer_lifecycle* lifecycle) {
    if (!lifecycle)
        return await_completion(c, milliseconds);
    return usb_wait_await_cancellable(&c->wait, milliseconds, bulk_stopping, lifecycle);
}
struct bulk_submit {
    struct usbd_urb* urb;
    struct usbd_pipe* pipe;
    unsigned char* buffer;
    unsigned size;
    int input;
    unsigned timeout_ms;
    struct completion* completion;
    unsigned* phase;
};
static int submit_bulk(void* context) {
    struct bulk_submit* s = (struct bulk_submit*)context;
    int rc = usbd_setup_bulk(s->urb, s->input ? URB_DIR_IN | URB_SHORT_XFER_OK : URB_DIR_OUT,
                             s->buffer, s->size);
    if (s->phase)
        *s->phase = rc == EOK ? USB_TRANSFER_PHASE_SUBMIT : USB_TRANSFER_PHASE_SETUP;
    if (rc == EOK) {
        rc = usbd_io(s->urb, s->pipe, completed, s->completion, s->timeout_ms);
        if (s->phase && rc == EOK)
            *s->phase = USB_TRANSFER_PHASE_CALLBACK;
    }
    return rc;
}
/* timeout_ms: usbd_io timeout of the transfer; the completion is awaited 1 s longer (2000 everywhere, except the session's
 * bulk IN reads, see capture_transfer) */
static int bulk_transfer_t(struct usbd_urb* urb, struct usbd_pipe* pipe, unsigned char* buffer,
                         unsigned size, int input, _Uint32t* status, _Uint32t* actual,
                         int* completion_rc, unsigned timeout_ms,
                         struct usb_transfer_lifecycle* lifecycle, unsigned* phase,
                         void (*observe_callback)(void*, int), void* observe_context) {
    struct completion c;
    struct bulk_submit submit;
    int rc, waited;
    memset(&c, 0, sizeof(c));
    c.observe_callback = observe_callback;
    c.observe_context = observe_context;
    c.input = input;
    if (phase)
        *phase = USB_TRANSFER_PHASE_INIT;
    rc = usb_wait_init(&c.wait);
    if (rc) {
        *status = 0; *actual = 0; *completion_rc = -1;
        printf("AA_BULK_COMPLETION_INIT_FAILED rc=%d\n", rc);
        return rc;
    }
    submit.urb = urb; submit.pipe = pipe; submit.buffer = buffer; submit.size = size;
    submit.input = input; submit.timeout_ms = timeout_ms; submit.completion = &c; submit.phase = phase;
    rc = lifecycle ? usb_transfer_submit_guarded(lifecycle, input, submit_bulk, &submit) : submit_bulk(&submit);
    if (rc == EOK) waited = await_bulk_completion(&c, timeout_ms + 1000, lifecycle);
    else waited = 0;
    if (rc == EOK && waited != 1) {
        int abort_owned = !lifecycle || usb_transfer_claim_abort(lifecycle, input);
        printf("AA_BULK_WAIT_END session=%s direction=%s cause=%s abort_owned=%d retry=0 uptime_ms=%lld\n",
               usb_transport_session_id(), input ? "IN" : "OUT", waited == -ECANCELED ? "cancelled" :
               waited == 0 ? "callback_timeout" : "wait_error", abort_owned, usb_transport_now());
        if (abort_owned)
            printf("AA_BULK_ABORT direction=%s initiator=wait rc=%d uptime_ms=%lld\n",
                   input ? "IN" : "OUT", usbd_abort_pipe(pipe), usb_transport_now());
        if (await_completion(&c, 1000) != 1) {
            /* Do not free buffers/URBs still referenced by the USB callback. */
            puts("AA_BULK_ABORT_UNCONFIRMED_EXITING_NO_RETRY");
            _exit(6);
        }
        if (waited == -ECANCELED && c.rc != EINTR
#ifdef USBD_STATUS_ABORTED
            && !(c.rc == EOK && (c.status & USBD_URB_STATUS_MASK) == USBD_STATUS_ABORTED)
#endif
           )
            rc = EOK; /* Preserve the callback result for attribution and diagnostics. */
        else
            rc = waited < 0 ? -waited : ETIMEDOUT;
    }
    if (lifecycle && rc != USB_TRANSFER_STOPPED)
        usb_transfer_finished(lifecycle, input);
    if (phase && waited == 1 && c.wait.done)
        *phase = USB_TRANSFER_PHASE_COMPLETE;
    *status = c.status; *actual = c.actual;
    *completion_rc = c.wait.done ? c.rc : -1;
    usb_wait_destroy(&c.wait);
    return rc;
}
int usb_bulk_transfer(struct usbd_urb* urb, struct usbd_pipe* pipe, unsigned char* buffer,
                         unsigned size, int input, _Uint32t* status, _Uint32t* actual) {
    int completion_rc;
    int rc = bulk_transfer_t(urb, pipe, buffer, size, input, status, actual, &completion_rc, 2000, 0, 0, 0, 0);
    return rc == EOK ? completion_rc : rc;
}

void capture_usb_close(struct capture_usb* c)
{
    int i;
    for (i = 0; i < 2; ++i) {
        if (c->urb[i]) usbd_free_urb(c->urb[i]);
        if (c->dma[i]) usbd_free(c->dma[i]);
        if (c->pipe[i]) usbd_close_pipe(c->pipe[i]);
        c->urb[i] = NULL;
        c->dma[i] = NULL;
        c->pipe[i] = NULL;
    }
    if (c->diagnostics_ready) pthread_mutex_destroy(&c->diagnostics_mutex);
    if (c->lifecycle_ready) usb_transfer_lifecycle_destroy(&c->lifecycle);
    c->diagnostics_ready = c->lifecycle_ready = 0;
}

int capture_usb_open(struct capture_usb* c, struct usbd_device* device, const usbd_device_instance_t* instance,
                     unsigned read_size, unsigned attempt, unsigned (*removal)(void*, long long*), void* context)
{
    struct usbd_desc_node *iface = NULL, *ep = NULL;
    usbd_descriptors_t *ed, *bin = NULL, *bout = NULL;
    int i, rc, outcome = -1;
    memset(c, 0, sizeof(*c));
    c->attempt = attempt;
    c->removal_snapshot = removal;
    c->removal_context = context;
    if (!removal || !read_size || read_size > NBT_CAPTURE_MAX_TRANSFER) return -1;
    if (!usbd_interface_descriptor(device, instance->config, instance->iface, instance->alternate, &iface))
        goto failed;
    for (i = 0; (ed = usbd_parse_descriptors(device, iface, USB_DESC_ENDPOINT, i, &ep)); ++i) {
        if ((ed->endpoint.bmAttributes & 3) != USB_ATTRIB_BULK) continue;
        if (ed->endpoint.bEndpointAddress & USB_ENDPOINT_IN) bin = ed; else bout = ed;
    }
    if (!bin || !bout) goto failed;
    if ((rc = usbd_open_pipe(device, bin, &c->pipe[1])) != EOK) {
        c->pipe[1] = NULL;
        outcome = rc == ENODEV ? CAPTURE_USB_OPEN_STALE : 0;
        goto failed;
    }
    if ((rc = usbd_open_pipe(device, bout, &c->pipe[0])) != EOK) {
        c->pipe[0] = NULL;
        outcome = rc == ENODEV ? CAPTURE_USB_OPEN_STALE : 0;
        goto failed;
    }
    rc = usb_transfer_lifecycle_init(&c->lifecycle);
    if (rc) {
        printf("AA_USB_CAPTURE_START_FAILED lifecycle_rc=%d\n", rc);
        goto failed;
    }
    c->lifecycle_ready = 1;
    rc = pthread_mutex_init(&c->diagnostics_mutex, NULL);
    if (rc) {
        printf("AA_USB_CAPTURE_START_FAILED diagnostics_mutex_rc=%d\n", rc);
        goto failed;
    }
    c->diagnostics_ready = 1;
    c->capacity[0] = NBT_CAPTURE_MAX_TRANSFER;
    c->capacity[1] = read_size;
    c->out_max_packet = usb_packet_size((unsigned)bout->endpoint.wMaxPacketSize);
    for (i = 0; i < 2; ++i) {
        c->urb[i] = usbd_alloc_urb(NULL);
        c->dma[i] = (unsigned char*)usbd_alloc(c->capacity[i]);
    }
    if (!c->out_max_packet || !c->urb[0] || !c->urb[1] || !c->dma[0] || !c->dma[1])
        goto failed;
    printf("AA_USB_CAPTURE_TARGET session=%s attempt=%u bus=%u device=%u generation=%u in=0x%02x out=0x%02x "
           "read_size=%u in_max_packet=%u out_max_packet=%u uptime_ms=%lld\n",
           usb_transport_session_id(), attempt, (unsigned)instance->path, (unsigned)instance->devno,
           (unsigned)instance->generation, (unsigned)bin->endpoint.bEndpointAddress,
           (unsigned)bout->endpoint.bEndpointAddress, c->capacity[1],
           usb_packet_size((unsigned)bin->endpoint.wMaxPacketSize), c->out_max_packet, usb_transport_now());
    return 1;
failed:
    printf("AA_USB_CAPTURE_START_FAILED session=%s attempt=%u outcome=%d\n", usb_transport_session_id(), attempt, outcome);
    capture_usb_close(c);
    return outcome;
}

static void capture_callback_observed(void* context, int input) {
    struct capture_usb* c = (struct capture_usb*)context;
    pthread_mutex_lock(&c->diagnostics_mutex);
    usb_observation_callback(&c->observation[input]);
    pthread_mutex_unlock(&c->diagnostics_mutex);
}
int capture_transfer(void* context,int input,unsigned char* data,unsigned* size) {
    struct capture_usb* c=(struct capture_usb*)context;
    _Uint32t status=0,actual=0;int rc,completion_rc,interrupted,ok;
    unsigned phase = USB_TRANSFER_PHASE_NONE;
    unsigned requested = *size;
    long long began_ms = usb_transport_now();
    if (input < 0 || input > 1 || !*size || *size > c->capacity[input]) {
        printf("AA_USB_CAPTURE_BAD_REQUEST direction=%d requested=%u\n", input, *size);
        return 0;
    }
    if(!input)memcpy(c->dma[0],data,*size);
    pthread_mutex_lock(&c->diagnostics_mutex);
    usb_observation_begin(&c->observation[input], began_ms);
    pthread_mutex_unlock(&c->diagnostics_mutex);
    /* A 10 s IN wait tolerates brief pauses and leaves room below the supervisor's 15 s watchdog for
     * the 1 s callback grace, 1 s abort grace and 2 s socket handoff. */
    rc=bulk_transfer_t(c->urb[input],c->pipe[input],c->dma[input],*size,input,&status,&actual,
                       &completion_rc,input?10000:2000,&c->lifecycle,&phase,capture_callback_observed,c);
    {
        const long long ended_ms = usb_transport_now();
        const unsigned elapsed_ms = began_ms >= 0 && ended_ms >= began_ms ? (unsigned)(ended_ms - began_ms) : 0;
        ok = rc == EOK && completion_rc == EOK &&
             (status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP &&
             actual <= requested && (input || actual == requested);
        pthread_mutex_lock(&c->diagnostics_mutex);
        interrupted = !ok && usb_observation_interrupted(&c->observation[input], c->clean_shutdown,
                                                        rc, USB_TRANSFER_STOPPED, ECANCELED);
        usb_transfer_diag_record(&c->diagnostics[input], ok || interrupted, phase, requested, actual,
                                 elapsed_ms, rc, completion_rc, status);
        if (interrupted)
            c->diagnostics[input].interruptions = usb_diag_saturate_add(c->diagnostics[input].interruptions);
        if (!ok && !interrupted) {
            c->stale_device |= rc == ENODEV || completion_rc == ENODEV;
            c->timed_out |= rc == ETIMEDOUT || completion_rc == ETIMEDOUT;
        }
        c->observation[input].in_flight = 0;
        pthread_mutex_unlock(&c->diagnostics_mutex);
    }
    if(!ok){
        const long long failed_at_ms = usb_transport_now();
        long long removal_ms;
        unsigned removal_seen = c->removal_snapshot(c->removal_context, &removal_ms);
        printf("AA_USB_%s_%s session=%s attempt=%u rc=%d status=%08x bytes=%u completion_rc=%d requested=%u "
               "phase=%u submitted=%d callback=%d class=%s actual_valid=%d retry=0 "
               "elapsed_ms=%lld uptime_ms=%lld removal_seen=%u removal_ms=%lld\n",
               input?"IN":"OUT",interrupted?"INTERRUPTED_OUTCOME_UNKNOWN":"FAILED",
               usb_transport_session_id(),c->attempt,rc,(unsigned)status,(unsigned)actual,completion_rc,*size,phase,
               phase >= USB_TRANSFER_PHASE_CALLBACK,completion_rc != -1,
               usb_diag_status_class(completion_rc, status), completion_rc == EOK,
               began_ms >= 0 && failed_at_ms >= began_ms ? failed_at_ms - began_ms : -1,
               failed_at_ms,removal_seen,removal_ms);
        return 0;
    }
    if(input)memcpy(data,c->dma[1],actual);
    else if (usb_out_needs_zlp(actual, c->out_max_packet)) {
        /* A packet-aligned bulk OUT transfer needs a ZLP so the phone's gadget read terminates. */
        _Uint32t zlp_status = 0, zlp_actual = 0;
        int zlp_completion_rc;
        unsigned zlp_phase = USB_TRANSFER_PHASE_NONE;
        pthread_mutex_lock(&c->diagnostics_mutex);
        usb_observation_begin(&c->observation[0], usb_transport_now());
        pthread_mutex_unlock(&c->diagnostics_mutex);
        int zlp_rc = bulk_transfer_t(c->urb[0], c->pipe[0], c->dma[0], 0, 0,
                                     &zlp_status, &zlp_actual, &zlp_completion_rc, 2000, &c->lifecycle, &zlp_phase,
                                     capture_callback_observed, c);
        const int zlp_ok = usb_zlp_succeeded(zlp_rc, zlp_completion_rc, zlp_status,
                                             USBD_URB_STATUS_MASK, USBD_STATUS_CMP, zlp_actual);
        pthread_mutex_lock(&c->diagnostics_mutex);
        interrupted = !zlp_ok && usb_observation_interrupted(&c->observation[0], c->clean_shutdown,
                                                            zlp_rc, USB_TRANSFER_STOPPED, ECANCELED);
        usb_transfer_diag_zlp(&c->diagnostics[0], zlp_ok || interrupted);
        if (interrupted)
            c->diagnostics[0].interruptions = usb_diag_saturate_add(c->diagnostics[0].interruptions);
        if (!zlp_ok && !interrupted) {
            c->stale_device |= zlp_rc == ENODEV || zlp_completion_rc == ENODEV;
            c->timed_out |= zlp_rc == ETIMEDOUT || zlp_completion_rc == ETIMEDOUT;
        }
        c->observation[0].in_flight = 0;
        pthread_mutex_unlock(&c->diagnostics_mutex);
        if (!zlp_ok) {
            const long long failed_at_ms = usb_transport_now();
            long long removal_ms;
            unsigned removal_seen = c->removal_snapshot(c->removal_context, &removal_ms);
            printf("AA_USB_OUT_%s session=%s attempt=%u rc=%d status=%08x bytes=%u completion_rc=%d requested=0 "
                   "phase=%u submitted=%d callback=%d class=%s actual_valid=%d retry=0 "
                   "uptime_ms=%lld removal_seen=%u removal_ms=%lld\n",
                   interrupted ? "INTERRUPTED_OUTCOME_UNKNOWN" : "FAILED",
                   usb_transport_session_id(),c->attempt,zlp_rc, (unsigned)zlp_status, (unsigned)zlp_actual, zlp_completion_rc,
                   zlp_phase,zlp_phase >= USB_TRANSFER_PHASE_CALLBACK,zlp_completion_rc != -1,
                   usb_diag_status_class(zlp_completion_rc, zlp_status), zlp_completion_rc == EOK,
                   failed_at_ms, removal_seen, removal_ms);
            return 0;
        }
    }
    *size=actual;return 1;
}
void capture_cancel(void* context, int clean_shutdown) {
    struct capture_usb* c = (struct capture_usb*)context;
    unsigned active;
    int rc;
    pthread_mutex_lock(&c->diagnostics_mutex);
    c->clean_shutdown = clean_shutdown;
    if (clean_shutdown) {
        usb_observation_cancel(&c->observation[0]);
        usb_observation_cancel(&c->observation[1]);
    }
    pthread_mutex_unlock(&c->diagnostics_mutex);
    active = usb_transfer_cancel(&c->lifecycle);
    pthread_mutex_lock(&c->diagnostics_mutex);
    if (clean_shutdown && (active & 1))
        usb_observation_cancel(&c->observation[0]);
    if (clean_shutdown && (active & 2))
        usb_observation_cancel(&c->observation[1]);
    pthread_mutex_unlock(&c->diagnostics_mutex);
    if (active & 1) {
        rc = usbd_abort_pipe(c->pipe[0]);
        printf("AA_USB_CANCEL direction=OUT initiator=shutdown rc=%d uptime_ms=%lld\n", rc, usb_transport_now());
        if (rc != EOK) {
            pthread_mutex_lock(&c->diagnostics_mutex);
            c->diagnostics[0].abort_failures = usb_diag_saturate_add(c->diagnostics[0].abort_failures);
            pthread_mutex_unlock(&c->diagnostics_mutex);
        }
    }
    if (active & 2) {
        rc = usbd_abort_pipe(c->pipe[1]);
        printf("AA_USB_CANCEL direction=IN initiator=shutdown rc=%d uptime_ms=%lld\n", rc, usb_transport_now());
        if (rc != EOK) {
            pthread_mutex_lock(&c->diagnostics_mutex);
            c->diagnostics[1].abort_failures = usb_diag_saturate_add(c->diagnostics[1].abort_failures);
            pthread_mutex_unlock(&c->diagnostics_mutex);
        }
    }
}
void capture_diagnostics(struct capture_usb* c, const char* kind) {
    struct usb_transfer_diag diagnostics[2];
    struct usb_transfer_observation observations[2];
    const long long now = usb_transport_now();
    int i;
    pthread_mutex_lock(&c->diagnostics_mutex);
    memcpy(diagnostics, c->diagnostics, sizeof(diagnostics));
    memcpy(observations, c->observation, sizeof(observations));
    pthread_mutex_unlock(&c->diagnostics_mutex);
    for (i = 0; i < 2; ++i) {
        const struct usb_transfer_diag* d = &diagnostics[i];
        const long long in_flight_ms = observations[i].in_flight && observations[i].started_ms >= 0 &&
                                      now >= observations[i].started_ms ? now - observations[i].started_ms : -1;
        printf("AA_USB_TRANSPORT_%s session=%s direction=%s attempts=%llu bytes_requested=%llu bytes_actual=%llu "
               "failures=%u interruptions=%u abort_failures=%u zlp_attempts=%u zlp_failures=%u max_request=%u max_actual=%u "
               "max_elapsed_ms=%u in_flight_ms=%lld first_phase=%u first_rc=%d first_completion_rc=%d "
               "first_status=%08x first_request=%u first_actual=%u first_elapsed_ms=%u\n",
               kind, usb_transport_session_id(), i ? "IN" : "OUT", d->attempts, d->bytes_requested, d->bytes_actual,
               d->failures, d->interruptions, d->abort_failures, d->zlp_attempts, d->zlp_failures, d->max_request, d->max_actual,
               d->max_elapsed_ms, in_flight_ms, d->first_failure, d->first_io_rc, d->first_completion_rc,
               d->first_status, d->first_request, d->first_actual, d->first_elapsed_ms);
    }
}
void capture_snapshot(void* context) {
    capture_diagnostics((struct capture_usb*)context, "SNAPSHOT");
}
int capture_stop_requested(void* context) {
    struct capture_usb* c = (struct capture_usb*)context;
    long long removed_ms;
    return c->removal_snapshot(c->removal_context, &removed_ms) != 0;
}
