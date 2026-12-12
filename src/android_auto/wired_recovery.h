#ifndef NBT_WIRED_RECOVERY_H
#define NBT_WIRED_RECOVERY_H

#include "aa_video_capture.h"

enum wired_action_result {
    WIRED_ACTION_FAILED,
    WIRED_ACTION_COMPLETED,
    WIRED_ACTION_REENUMERATE
};

struct wired_recovery_ops {
    int (*session)(void*, char*, int*);
    enum wired_action_result (*action)(void*, int);
    char (*guard)(void*);
    char (*observe)(void*);
    int (*notify)(void*, char);
    char (*prepare)(void*);
};

static inline int wired_recoverable(char event)
{
    return event == NBT_CAPTURE_END_TRANSPORT || event == NBT_CAPTURE_END_TIMEOUT ||
           event == NBT_CAPTURE_END_TLS;
}

static inline int wired_recovery_run(const struct wired_recovery_ops* ops, void* context, char* terminal)
{
    int step = 0, result = 3;
    for (;;) {
        int ready = 0;
        char interrupted;
        *terminal = NBT_CAPTURE_END_UNKNOWN;
        result = ops->session(context, terminal, &ready);
        if (ready) step = 0;
        if (!wired_recoverable(*terminal) || step == 2)
            break;
        interrupted = ops->guard(context);
        if (interrupted) {
            *terminal = interrupted;
            break;
        }
        if (!ops->notify(context, NBT_CAPTURE_RECOVERING)) {
            *terminal = NBT_CAPTURE_END_UNKNOWN;
            break;
        }
        {
            enum wired_action_result action = ops->action(context, step++);
            if (action != WIRED_ACTION_COMPLETED) {
                interrupted = ops->guard(context);
                if (interrupted) *terminal = interrupted;
                else if (action == WIRED_ACTION_REENUMERATE) *terminal = NBT_CAPTURE_END_USB_STALE;
                break;
            }
        }
        interrupted = ops->observe(context);
        if (interrupted) {
            *terminal = interrupted;
            break;
        }
        interrupted = ops->prepare(context);
        if (interrupted) {
            *terminal = interrupted;
            break;
        }
    }
    return result;
}

#endif
