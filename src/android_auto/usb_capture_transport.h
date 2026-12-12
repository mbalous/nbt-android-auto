#ifndef NBT_USB_CAPTURE_TRANSPORT_H
#define NBT_USB_CAPTURE_TRANSPORT_H

#include <sys/usbdi.h>
#include <pthread.h>
#include "usb_transfer_lifecycle.h"
#include "usb_transport_diag.h"

struct capture_usb {
    struct usbd_urb* urb[2];
    struct usbd_pipe* pipe[2];
    unsigned char* dma[2];
    unsigned capacity[2];
    unsigned out_max_packet;
    struct usb_transfer_lifecycle lifecycle;
    pthread_mutex_t diagnostics_mutex;
    int clean_shutdown;
    int stale_device, timed_out;
    unsigned attempt;
    struct usb_transfer_diag diagnostics[2];
    struct usb_transfer_observation observation[2];
    unsigned (*removal_snapshot)(void*, long long*);
    void* removal_context;
    int lifecycle_ready, diagnostics_ready;
};

enum { CAPTURE_USB_OPEN_STALE = -2 };

int usb_bulk_transfer(struct usbd_urb*, struct usbd_pipe*, unsigned char*, unsigned, int, _Uint32t*, _Uint32t*);
const char* usb_transport_session_id(void);
int capture_usb_open(struct capture_usb*, struct usbd_device*, const usbd_device_instance_t*, unsigned, unsigned,
                     unsigned (*)(void*, long long*), void*);
void capture_usb_close(struct capture_usb*);
int capture_transfer(void*, int, unsigned char*, unsigned*);
void capture_cancel(void*, int);
void capture_snapshot(void*);
int capture_stop_requested(void*);
void capture_diagnostics(struct capture_usb*, const char*);

#endif
