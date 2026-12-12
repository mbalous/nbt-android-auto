#ifndef NBT_AA_VIDEO_CAPTURE_H
#define NBT_AA_VIDEO_CAPTURE_H
#ifdef __cplusplus
extern "C" {
#endif
#define NBT_CAPTURE_MAX_TRANSFER 65536U
#define NBT_USB_RECOVERY_OBSERVE_MS 5000
enum nbt_capture_event {
    NBT_CAPTURE_READY = 'R',
    NBT_CAPTURE_RECOVERING = 'S',
    NBT_CAPTURE_PREPARE = 'N',
    NBT_CAPTURE_STEP_VERSION = 'v',
    NBT_CAPTURE_STEP_TLS = 't',
    NBT_CAPTURE_STEP_DISCOVERY = 'd',
    NBT_CAPTURE_END_UNKNOWN = 'U',
    NBT_CAPTURE_END_CANCELLED = 'C',
    NBT_CAPTURE_END_REMOVED = 'D',
    NBT_CAPTURE_END_USB_STALE = 'G',
    NBT_CAPTURE_END_TRANSPORT = 'T',
    NBT_CAPTURE_END_TIMEOUT = 'O',
    NBT_CAPTURE_END_PROTOCOL = 'P',
    NBT_CAPTURE_END_VERSION = 'V',
    NBT_CAPTURE_END_TLS = 'L',
    NBT_CAPTURE_END_PEER_VERIFICATION = 'F',
    NBT_CAPTURE_END_CLOCK = 'K',
    NBT_CAPTURE_END_PEER_EXIT = 'B',
    NBT_CAPTURE_END_UNSUPPORTED = 'I'
};
/* One reader and one writer run concurrently. Transfer must bound its waits
 * and use separate buffers/URBs for each direction. Returns 1 on success
 * and updates the size; a successful IN may return zero bytes. */
typedef int (*nbt_capture_transfer)(void*, int input, unsigned char*, unsigned*);
typedef void (*nbt_capture_cancel)(void*, int clean_shutdown);
typedef int (*nbt_capture_stop_requested)(void*);
typedef void (*nbt_capture_snapshot)(void*);
int nbt_video_capture_run(nbt_capture_transfer transfer, nbt_capture_cancel cancel,
                          nbt_capture_stop_requested stop_requested, nbt_capture_snapshot snapshot, void* context,
                          const char* prefix, unsigned read_size, char* terminal_event, int* stable_ready);
int nbt_video_capture_stopped(void);
void nbt_video_capture_request_stop(void);
#ifdef __cplusplus
}
#endif
#endif
