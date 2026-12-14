/* nbt_reset - reboot the NBT head unit from the head unit itself.
 * Sends UDS 11 01 (hardReset) to ECU 0x63 (head unit) through the gateway's HSFZ port 6801, the same request as
 * nbt_reset.py on the laptop and Tool32's STEUERGERAETE_RESET.
 *   nbt_reset            find the gateway with the HSFZ 6811 broadcast, then reset
 *   nbt_reset <ip>       use this gateway address
 *   nbt_reset -n [ip]    only find / connect to the gateway, no reset (test)
 * Car 2026-11-12: from the head unit, 169.254.255.255 gives "No route to host"; 255.255.255.255 is tried next.
 * With the address given, the reset was accepted and the head unit rebooted.
 * The Android Auto plugin runs it from the "Restart now" button.
 */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define TESTER 0xF4
#define HU 0x63

enum {
    RESET_ACCEPTED = 0, GATEWAY_FAILED = 1, RESET_REFUSED = 2, RESET_UNCONFIRMED = 3,
    BUSY_RETRIES = 2, BUSY_BACKOFF_MS = 1000, RESET_BUDGET_MS = 18000
};

static int64_t now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) return -1;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int64_t limit_ms(int64_t deadline, int ms)
{
    int64_t now = now_ms();
    if (now < 0) return -1;
    return now + ms < deadline ? now + ms : deadline;
}

static int wait_fd(int fd, int writing, int64_t deadline)
{
    if (fd >= FD_SETSIZE) { errno = EINVAL; return -1; }
    for (;;) {
        fd_set set;
        struct timeval tv;
        int ready;
        int64_t now = now_ms(), remaining;
        if (now < 0) return -1;
        remaining = deadline - now;
        if (remaining <= 0) { errno = ETIMEDOUT; return -1; }
        FD_ZERO(&set);
        FD_SET(fd, &set);
        tv.tv_sec = remaining / 1000;
        tv.tv_usec = (remaining % 1000) * 1000;
        ready = select(fd + 1, writing ? NULL : &set, writing ? &set : NULL, NULL, &tv);
        if (ready > 0) return 0;
        if (!ready) { errno = ETIMEDOUT; return -1; }
        if (errno != EINTR) return -1;
    }
}

/* HSFZ identification broadcast to one address; the gateway answers from its own address */
static int discover_at(const char *bcast, struct in_addr *gw, int64_t deadline)
{
    static const unsigned char ident[6] = {0, 0, 0, 0, 0x00, 0x11};
    unsigned char buf[512];
    struct sockaddr_in to, from;
    socklen_t len = sizeof(from);
    int on = 1, s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(6811);
    to.sin_addr.s_addr = inet_addr(bcast);
    if (sendto(s, ident, sizeof(ident), 0, (struct sockaddr *)&to, sizeof(to)) < 0) {
        fprintf(stderr, "broadcast %s: %s\n", bcast, strerror(errno));
        close(s);
        return -1;
    }
    deadline = limit_ms(deadline, 4000);
    if (deadline < 0 || wait_fd(s, 0, deadline) < 0 ||
        recvfrom(s, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr *)&from, &len) <= 0) {
        close(s);
        return -1;
    }
    close(s);
    *gw = from.sin_addr;
    return 0;
}

static int discover(struct in_addr *gw, int64_t deadline)
{
    return discover_at("169.254.255.255", gw, deadline) == 0 ||
           discover_at("255.255.255.255", gw, deadline) == 0 ? 0 : -1;
}

static int transfer(int s, unsigned char *in, const unsigned char *out, size_t size,
                    int64_t deadline, size_t *done)
{
    *done = 0;
    while (*done < size) {
        ssize_t n;
        if (wait_fd(s, out != NULL, deadline) < 0) return -1;
        n = out ? write(s, out + *done, size - *done) : read(s, in + *done, size - *done);
        if (n > 0) *done += (size_t)n;
        else if (!n) { errno = ECONNRESET; return -1; }
        else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) return -1;
    }
    return 0;
}

static int connect_gateway(const struct sockaddr_in *gw, int64_t deadline)
{
    int s, flags, err = 0, saved;
    socklen_t elen = sizeof(err);
    deadline = limit_ms(deadline, 5000);
    if (deadline < 0) return -1;
    if (deadline <= now_ms()) { errno = ETIMEDOUT; return -1; }
    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    flags = fcntl(s, F_GETFL, 0);
    if (flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK) < 0) goto fail;
    if (connect(s, (const struct sockaddr *)gw, sizeof(*gw)) == 0) return s;
    if (errno != EINPROGRESS || wait_fd(s, 1, deadline) < 0 ||
        getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &elen) < 0) goto fail;
    if (!err) return s;
    errno = err;
fail:
    saved = errno;
    close(s);
    errno = saved;
    return -1;
}

static int request_reset(int s, int64_t deadline)
{
    static const unsigned char req[] = {0, 0, 0, 4, 0, 1, TESTER, HU, 0x11, 0x01};
    static const unsigned char alive[] = {0, 0, 0, 2, 0, 0x13, 0, TESTER};
    int attempt;

    for (attempt = 0; ; ++attempt) {
        unsigned char hdr[6], body[256];
        size_t done;
        int pending = 0;
        if (transfer(s, NULL, req, sizeof(req), deadline, &done) < 0) {
            perror("send reset");
            return attempt || done ? RESET_UNCONFIRMED : GATEWAY_FAILED;
        }
        for (;;) {
            uint32_t len;
            unsigned ctrl;
            if (transfer(s, hdr, NULL, sizeof(hdr), deadline, &done) < 0) {
                perror("read HSFZ header; reset unconfirmed");
                return RESET_UNCONFIRMED;
            }
            len = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | hdr[3];
            ctrl = ((unsigned)hdr[4] << 8) | hdr[5];
            if (len > sizeof(body) || (ctrl == 1 && len < 3)) {
                fprintf(stderr, "invalid HSFZ frame: control %04X, length %u; reset unconfirmed\n",
                        ctrl, (unsigned)len);
                return RESET_UNCONFIRMED;
            }
            if (transfer(s, body, NULL, len, deadline, &done) < 0) {
                perror("read HSFZ body; reset unconfirmed");
                return RESET_UNCONFIRMED;
            }
            if (ctrl == 0x0002) continue;
            if (ctrl == 0x0012) {
                if (transfer(s, NULL, alive, sizeof(alive), deadline, &done) == 0) continue;
                perror("send HSFZ alive response; reset unconfirmed");
                return RESET_UNCONFIRMED;
            }
            if (ctrl >= 0x0040 && ctrl <= 0x004F) {
                fprintf(stderr, "HSFZ server error %04X; reset unconfirmed\n", ctrl);
                return RESET_UNCONFIRMED;
            }
            if (ctrl != 0x0001 || body[0] != HU || body[1] != TESTER) continue;
            if (len >= 4 && body[2] == 0x51 && body[3] == 0x01) {
                puts("reset accepted (51 01), rebooting");
                return RESET_ACCEPTED;
            }
            if (len < 5 || body[2] != 0x7F || body[3] != 0x11) continue;
            if (body[4] == 0x78) {
                pending = 1;
                continue;
            }
            if (body[4] == 0x21 && !pending && attempt < BUSY_RETRIES) {
                int64_t now = now_ms();
                if (now >= 0 && deadline - now > BUSY_BACKOFF_MS) {
                    struct timespec delay = {BUSY_BACKOFF_MS / 1000, (BUSY_BACKOFF_MS % 1000) * 1000000L};
                    fprintf(stderr, "reset busy (7F 11 21), retrying\n");
                    while (nanosleep(&delay, &delay) < 0) {
                        if (errno != EINTR) {
                            perror("wait before retry");
                            return RESET_REFUSED;
                        }
                        now = now_ms();
                        if (now < 0 || now >= deadline) {
                            fprintf(stderr, "reset still busy at deadline\n");
                            return RESET_REFUSED;
                        }
                    }
                    break;
                }
            }
            if (body[4] == 0x21 && pending) {
                fprintf(stderr, "busy reply after response pending; reset unconfirmed\n");
                return RESET_UNCONFIRMED;
            }
            fprintf(stderr, "reset refused: 7F 11 %02X\n", body[4]);
            return RESET_REFUSED;
        }
    }
}

static int run_reset(int argc, char **argv, int budget_ms,
                     int (*open_gateway)(const struct sockaddr_in *, int64_t))
{
    struct sockaddr_in gw;
    uint32_t address;
    int s, result, test = 0;
    int64_t deadline = now_ms();
    if (deadline < 0) { perror("monotonic clock"); return GATEWAY_FAILED; }
    deadline += budget_ms;

    memset(&gw, 0, sizeof(gw));
    gw.sin_family = AF_INET;
    gw.sin_port = htons(6801);
    if (argc > 1 && strcmp(argv[1], "-n") == 0) { test = 1; --argc; ++argv; }
    if (argc > 2 || (argc == 2 && inet_pton(AF_INET, argv[1], &gw.sin_addr) != 1)) {
        fprintf(stderr, "usage: nbt_reset [-n] [gateway IPv4 address]\n");
        return GATEWAY_FAILED;
    }
    if (argc == 1 && discover(&gw.sin_addr, deadline) != 0) {
        fprintf(stderr, "no gateway answered the 6811 broadcast; pass its address: nbt_reset <ip>\n");
        return GATEWAY_FAILED;
    }
    address = ntohl(gw.sin_addr.s_addr);
    if (!address || address >> 24 == 127 || address >= UINT32_C(0xe0000000)) {
        fprintf(stderr, "gateway must be a non-loopback unicast IPv4 address\n");
        return GATEWAY_FAILED;
    }
    printf("gateway %s\n", inet_ntoa(gw.sin_addr));
    fflush(stdout);

    s = open_gateway(&gw, deadline);
    if (s < 0) { perror("connect to gateway"); return GATEWAY_FAILED; }
    if (test) {
        puts("connected to the gateway's diagnostic port, no reset sent (-n)");
        result = RESET_ACCEPTED;
    } else if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("ignore SIGPIPE");
        result = GATEWAY_FAILED;
    } else {
        result = request_reset(s, deadline);
    }
    close(s);
    return result;
}

int main(int argc, char **argv)
{
    return run_reset(argc, argv, RESET_BUDGET_MS, connect_gateway);
}
