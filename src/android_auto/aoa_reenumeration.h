#ifndef NBT_AOA_REENUMERATION_H
#define NBT_AOA_REENUMERATION_H

enum AoaReenumerationAction {
    AOA_REENUMERATION_WAIT = 0,
    AOA_REENUMERATION_READY = 1,
    AOA_REENUMERATION_FAILED = 2,
    AOA_REENUMERATION_STOPPED = 3
};

enum AoaSwitchAction {
    AOA_SWITCH_WAIT = 0,
    AOA_SWITCH_RETRY = 1,
    AOA_SWITCH_UNSUPPORTED = 2
};

enum AoaSwitchExit {
    AOA_EXIT_STARTED = 0,
    AOA_EXIT_START_UNKNOWN = 4,
    AOA_EXIT_UNSUPPORTED = 6
};

static inline int aoa_switch_action(int exited, int exit_code)
{
    if (!exited || exit_code == AOA_EXIT_STARTED || exit_code == AOA_EXIT_START_UNKNOWN)
        return AOA_SWITCH_WAIT;
    return exited && exit_code == AOA_EXIT_UNSUPPORTED ? AOA_SWITCH_UNSUPPORTED : AOA_SWITCH_RETRY;
}

static inline int aoa_reenumeration_action(int stopping, int phone_type, int accessory_type,
                                           int ambiguous, long long now_ms, long long deadline_ms)
{
    if (stopping)
        return AOA_REENUMERATION_STOPPED;
    if (ambiguous || now_ms < 0 || deadline_ms < 0 || now_ms >= deadline_ms)
        return AOA_REENUMERATION_FAILED;
    if (phone_type == accessory_type)
        return AOA_REENUMERATION_READY;
    return AOA_REENUMERATION_WAIT;
}

#endif
