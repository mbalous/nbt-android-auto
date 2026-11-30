#ifndef NBT_CONNECTION_GATE_H
#define NBT_CONNECTION_GATE_H

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

typedef struct {
    long long absent_since;
} ConnectionGate;

/* A stopped supervisor cannot observe an unplug, so its previous grant is no
 * longer tied to a known attachment. Keep any explicit pending request. */
static int connection_gate_start(const char* grant)
{
    if (unlink(grant) && errno != ENOENT) {
        perror("connection gate: clear stale grant");
        return 0;
    }
    return 1;
}

/* A pending request is separate from the grant for the current attachment. Only consume
 * it after an unambiguous phone is present; never discard a request during an absence. */
static int connection_gate(ConnectionGate* gate, const char* request, const char* grant,
                           int gated, int scan_ok, int present, int candidate, long long now)
{
    int granted = access(grant, F_OK) == 0;
    if (!scan_ok) {
        gate->absent_since = 0;
        return 0;
    }
    if (!present) {
        if (!gate->absent_since) gate->absent_since = now;
        if (granted && now - gate->absent_since > 10000) {
            if (unlink(grant) && errno != ENOENT) perror("connection gate: remove grant");
        }
        return 0;
    }
    gate->absent_since = 0;
    if (!candidate) return 0;
    if (!granted && (!gated || access(request, F_OK) == 0)) {
        int fd = open(grant, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) {
            perror("connection gate: create grant");
            return !gated;
        }
        if (close(fd)) {
            perror("connection gate: close grant");
            if (unlink(grant) && errno != ENOENT) perror("connection gate: discard grant");
            return !gated;
        }
        granted = 1;
    }
    if (granted && unlink(request) && errno != ENOENT) {
        perror("connection gate: consume request");
        return !gated;
    }
    return !gated || granted;
}

#endif
