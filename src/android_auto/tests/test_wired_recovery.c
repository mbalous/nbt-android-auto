#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../wired_recovery.h"

struct fixture {
    char events[8], guards[8], observations[8], notifications[8];
    int stable[8], actions[8], sessions, guard_count, observation_count, action_count, notify_count, prepare_count;
    char prepare_result;
    int unavailable_step, stale_step;
};

static void require_test(int condition, const char* message)
{
    if (!condition) {
        fprintf(stderr, "wired recovery: %s\n", message);
        exit(1);
    }
}

static int run_session(void* context, char* event, int* stable)
{
    struct fixture* f = (struct fixture*)context;
    int n = f->sessions++;
    *event = f->events[n];
    *stable = f->stable[n];
    return *event == NBT_CAPTURE_END_PEER_EXIT ? 0 : 3;
}

static enum wired_action_result action(void* context, int step)
{
    struct fixture* f = (struct fixture*)context;
    f->actions[f->action_count++] = step;
    if (step == f->unavailable_step)
        return WIRED_ACTION_FAILED;
    if (step == f->stale_step)
        return WIRED_ACTION_REENUMERATE;
    return WIRED_ACTION_COMPLETED;
}

static char guard(void* context)
{
    struct fixture* f = (struct fixture*)context;
    return f->guards[f->guard_count++];
}

static char observe(void* context)
{
    struct fixture* f = (struct fixture*)context;
    return f->observations[f->observation_count++];
}

static int notify(void* context, char event)
{
    struct fixture* f = (struct fixture*)context;
    f->notifications[f->notify_count++] = event;
    return 1;
}

static char prepare(void* context)
{
    struct fixture* f = (struct fixture*)context;
    ++f->prepare_count;
    return f->prepare_result;
}

static struct fixture fixture(void)
{
    struct fixture f;
    memset(&f, 0, sizeof(f));
    f.unavailable_step = -1;
    f.stale_step = -1;
    return f;
}

int main(void)
{
    const struct wired_recovery_ops ops = {run_session, action, guard, observe, notify, prepare};
    struct fixture f = fixture();
    char terminal;
    f.events[0] = NBT_CAPTURE_END_TRANSPORT;
    f.events[1] = NBT_CAPTURE_END_TLS;
    f.events[2] = NBT_CAPTURE_END_PEER_EXIT;
    require_test(!wired_recovery_run(&ops, &f, &terminal) && terminal == NBT_CAPTURE_END_PEER_EXIT &&
                 f.sessions == 3 && f.action_count == 2 && f.actions[0] == 0 && f.actions[1] == 1 &&
                 f.observation_count == 2 && f.notify_count == 2, "reswitch then reset and retry");

    f = fixture();
    f.events[0] = f.events[1] = f.events[2] = NBT_CAPTURE_END_TIMEOUT;
    require_test(wired_recovery_run(&ops, &f, &terminal) == 3 && f.sessions == 3 &&
                 f.action_count == 2 && terminal == NBT_CAPTURE_END_TIMEOUT, "episode is bounded");

    f = fixture();
    f.events[0] = NBT_CAPTURE_END_PEER_VERIFICATION;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(!f.action_count && terminal == NBT_CAPTURE_END_PEER_VERIFICATION, "never recover certificate failure");

    f = fixture();
    f.events[0] = NBT_CAPTURE_END_TRANSPORT;
    f.guards[0] = NBT_CAPTURE_END_UNKNOWN;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(!f.action_count && terminal == NBT_CAPTURE_END_UNKNOWN, "ambiguous target forbids actions");

    f = fixture();
    f.events[0] = NBT_CAPTURE_END_TLS;
    f.observations[0] = NBT_CAPTURE_END_CANCELLED;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(f.sessions == 1 && f.action_count == 1 && terminal == NBT_CAPTURE_END_CANCELLED,
                 "cancellation during observation stops recovery");

    f = fixture();
    f.events[0] = f.events[1] = NBT_CAPTURE_END_TRANSPORT;
    f.observations[1] = NBT_CAPTURE_END_REMOVED;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(f.sessions == 2 && f.action_count == 2 && terminal == NBT_CAPTURE_END_REMOVED,
                 "removal after reset prevents reuse");

    f = fixture();
    f.events[0] = f.events[1] = NBT_CAPTURE_END_TRANSPORT;
    f.unavailable_step = 1;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(f.sessions == 2 && f.action_count == 2 && f.observation_count == 1,
                 "unavailable reset stops the episode");

    f = fixture();
    f.events[0] = f.events[1] = NBT_CAPTURE_END_TIMEOUT;
    f.stale_step = 1;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(f.sessions == 2 && f.action_count == 2 && f.observation_count == 1 &&
                 terminal == NBT_CAPTURE_END_USB_STALE, "reset ENODEV hands off without reusing the attachment");

    f = fixture();
    f.events[0] = NBT_CAPTURE_END_USB_STALE;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(f.sessions == 1 && !f.action_count && terminal == NBT_CAPTURE_END_USB_STALE,
                 "transfer ENODEV never attempts recovery on the stale handle");

    f = fixture();
    f.events[0] = NBT_CAPTURE_END_CLOCK;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(f.sessions == 1 && !f.action_count && terminal == NBT_CAPTURE_END_CLOCK,
                 "clock correction, not USB recovery, is needed after a date failure");

    f = fixture();
    f.events[0] = NBT_CAPTURE_END_TRANSPORT;
    f.prepare_result = NBT_CAPTURE_END_UNKNOWN;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(f.sessions == 1 && f.prepare_count == 1 && terminal == NBT_CAPTURE_END_UNKNOWN,
                 "failed supervisor preparation prevents another session");

    f = fixture();
    f.events[0] = f.events[1] = NBT_CAPTURE_END_TRANSPORT;
    f.events[2] = NBT_CAPTURE_END_PEER_EXIT;
    f.stable[1] = 1;
    wired_recovery_run(&ops, &f, &terminal);
    require_test(f.action_count == 2 && f.actions[0] == 0 && f.actions[1] == 0,
                 "stable authenticated session starts a new episode");
    puts("WIRED_RECOVERY_OK");
    return 0;
}
