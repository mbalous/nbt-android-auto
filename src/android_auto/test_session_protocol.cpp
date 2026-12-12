// Offline phone simulator: real AASession, AA frames and TLS, lab identities only.
// No USB/display access and no listening network socket.
#define NBT_TLS_PEER_ONLY
#include "test_tls_memory.cpp"
#include "aa_keys.hpp"
#include "aa_manifest.hpp"
#include "aa_proto.hpp"
#include "aa_session.hpp"
#include <sys/socket.h>
#include <sys/select.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <pthread.h>
#include <vector>

typedef std::vector<uint8_t> Bytes;
struct Frame { unsigned channel, flags; Bytes data; };

static bool read_exact(int fd, uint8_t* p, size_t size) {
    while (size) {
        fd_set fds; FD_ZERO(&fds); FD_SET(fd, &fds);
        struct timeval timeout = { 2, 0 };
        int ready = select(fd + 1, &fds, NULL, NULL, &timeout);
        if (ready < 0 && errno == EINTR) continue;
        require(ready > 0, "bounded peer read (not receiver idle timeout)");
        ssize_t n = read(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == ECONNRESET) return false;
        if (n == 0) return false;
        require(n > 0, "peer socket read");
        p += n; size -= n;
    }
    return true;
}
static Frame receive_frame(int fd) {
    uint8_t h[4];
    require(read_exact(fd, h, sizeof(h)), "frame header present");
    Frame f; f.channel = h[0]; f.flags = h[1];
    require((f.flags & 3) == 3, "receiver sends bulk frame");
    f.data.resize((h[2] << 8) | h[3]);
    require(!f.data.empty() && read_exact(fd, &f.data[0], f.data.size()), "frame body present");
    return f;
}
static unsigned message(const Bytes& bytes) {
    require(bytes.size() >= 2, "message id present");
    return (bytes[0] << 8) | bytes[1];
}
static void send_bytes(int fd, const Bytes& bytes) {
    for (size_t offset = 0; offset < bytes.size();) {
        size_t part = bytes.size() - offset;
        if (part > 3) part = 3; // Force partial stream writes, including frame headers.
        ssize_t n = write(fd, &bytes[offset], part);
        if (n < 0 && errno == EINTR) continue;
        require(n > 0, "peer fragmented socket write");
        offset += n;
    }
}
static void send_frame(int fd, unsigned channel, unsigned flags, const Bytes& body) {
    require(body.size() <= 65535, "test frame bound");
    Bytes wire;
    wire.push_back(channel); wire.push_back(flags);
    wire.push_back(body.size() >> 8); wire.push_back(body.size());
    wire.insert(wire.end(), body.begin(), body.end());
    send_bytes(fd, wire);
}
static Bytes msg(unsigned id) {
    Bytes b; b.push_back(id >> 8); b.push_back(id); return b;
}
static Bytes version(unsigned major = 1, unsigned status = 0) {
    Bytes b = msg(2);
    b.push_back(major >> 8); b.push_back(major);
    b.push_back(0); b.push_back(7);
    b.push_back(status >> 8); b.push_back(status);
    return b;
}
static int begin(nbt::AASession& session) {
    int sv[2];
    require(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
    require(session.start(sv[0]), "session start");
    Frame f = receive_frame(sv[1]);
    require(f.channel == 0 && f.flags == 3 && message(f.data) == 1, "version request");
    return sv[1];
}
static void expect_closed(nbt::AASession& session, int fd) {
    uint8_t byte;
    require(!read_exact(fd, &byte, 1), "session closes immediately without extra frames");
    session.stop(); close(fd);
}
static void feed_server(peer* server, const Bytes& bytes, size_t skip = 0) {
    require(skip <= bytes.size() && bytes.size() - skip <= sizeof(server->input) - server->used,
            "server input bound");
    memcpy(server->input + server->used, &bytes[skip], bytes.size() - skip);
    server->used += bytes.size() - skip;
}
static void negotiate(int fd, peer* server, peer* carrier) {
    send_frame(fd, 0, 3, version());
    bool complete = false;
    for (unsigned step = 0; step < 50; ++step) {
        Frame f = receive_frame(fd);
        require(f.channel == 0 && f.flags == 3, "plain control handshake");
        if (message(f.data) == 4) {
            require(complete && f.data.size() == 4 && f.data[2] == 8 && f.data[3] == 0,
                    "one successful AuthComplete after TLS");
            require(mbedtls_ssl_get_verify_result(&server->ssl) == 0, "receiver certificate verified");
            return;
        }
        require(message(f.data) == 3, "TLS handshake envelope");
        feed_server(server, f.data, 2);
        int rc = mbedtls_ssl_handshake(&server->ssl);
        require(rc == 0 || rc == MBEDTLS_ERR_SSL_WANT_READ, "simulated phone handshake");
        complete = rc == 0;
        for (size_t offset = 0; offset < carrier->used;) {
            size_t n = carrier->used - offset;
            if (n > 251) n = 251; // TLS record split across AA handshake messages.
            Bytes b = msg(3);
            b.insert(b.end(), carrier->input + offset, carrier->input + offset + n);
            send_frame(fd, 0, 3, b); offset += n;
        }
        carrier->used = 0;
    }
    require(0, "bounded handshake steps");
}
static void send_encrypted(int fd, peer* server, peer* carrier, unsigned channel,
                           const Bytes& body, bool tamper = false) {
    require(carrier->used == 0, "outgoing TLS queue drained");
    require(mbedtls_ssl_write(&server->ssl, &body[0], body.size()) == (int)body.size(), "phone TLS write");
    Bytes encrypted(carrier->input, carrier->input + carrier->used);
    carrier->used = 0;
    if (tamper) encrypted.back() ^= 1;
    send_frame(fd, channel, 0x0b, encrypted);
}
static Bytes receive_encrypted(int fd, peer* server, unsigned channel) {
    Frame f = receive_frame(fd);
    require(f.channel == channel && f.flags == 0x0b, "encrypted response channel");
    feed_server(server, f.data);
    uint8_t plain[16384];
    int n = mbedtls_ssl_read(&server->ssl, plain, sizeof(plain));
    require(n > 0, "phone TLS read");
    return Bytes(plain, plain + n);
}
static uint32_t discovery_channels(const Bytes& discovery) {
    uint32_t channels = 0;
    nbt::proto::PbReader reader(&discovery[2], discovery.size() - 2);
    nbt::proto::PbField field;
    while (reader.next(field)) {
        if (field.num != 1 || field.wire != nbt::proto::WIRE_LENGTH) continue;
        nbt::proto::PbReader service(field.data, field.len);
        nbt::proto::PbField descriptor;
        while (service.next(descriptor)) {
            if (descriptor.num == 1 && descriptor.wire == nbt::proto::WIRE_VARINT && descriptor.value < 32)
                channels |= uint32_t(1) << descriptor.value;
        }
        require(service.ok(), "well-formed discovery channel");
    }
    require(reader.ok(), "well-formed service discovery");
    return channels;
}

static bool input_event_has_field(const Bytes& event, unsigned number) {
    if (event.size() <= 2 || message(event) != 0x8001) return false;
    nbt::proto::PbReader reader(&event[2], event.size() - 2);
    nbt::proto::PbField field;
    while (reader.next(field))
        if (field.num == number && field.wire == nbt::proto::WIRE_LENGTH) return true;
    return false;
}

static void on_audio(uint8_t channel, const uint8_t* pcm, size_t size, uint64_t pts, void* ctx) {
    require(channel == 9 && size == 4 && pts == 42 && pcm[0] == 0x12 && pcm[3] == 0x78,
            "PCM callback preserves channel/payload/timestamp");
    ++*(unsigned*)ctx;
}
struct ReadyEvents {
    pthread_mutex_t mutex;
    unsigned count;
    ReadyEvents() : count(0) { pthread_mutex_init(&mutex, NULL); }
    ~ReadyEvents() { pthread_mutex_destroy(&mutex); }
    unsigned get() {
        pthread_mutex_lock(&mutex);
        unsigned value = count;
        pthread_mutex_unlock(&mutex);
        return value;
    }
};
static void on_ready(uint64_t output_bytes, void* ctx) {
    ReadyEvents* events = static_cast<ReadyEvents*>(ctx);
    require(output_bytes > 0, "readiness identifies the discovery response boundary");
    pthread_mutex_lock(&events->mutex);
    ++events->count;
    pthread_mutex_unlock(&events->mutex);
}
static void wait_ready(ReadyEvents& events, unsigned count) {
    for (unsigned i = 0; i < 200 && events.get() < count; ++i) usleep(10000);
    require(events.get() == count, "one readiness event after service discovery");
}
struct PhoneCalls {
    pthread_mutex_t mutex;
    unsigned count;
    unsigned active;
    bool in_call;
    PhoneCalls() : count(0), active(0), in_call(false) { pthread_mutex_init(&mutex, NULL); }
    ~PhoneCalls() { pthread_mutex_destroy(&mutex); }
};
static void on_phone(bool in_call, void* ctx) {
    PhoneCalls* calls = static_cast<PhoneCalls*>(ctx);
    pthread_mutex_lock(&calls->mutex);
    ++calls->count;
    if (in_call) ++calls->active;
    calls->in_call = in_call;
    pthread_mutex_unlock(&calls->mutex);
}
static void configure_identity() {
    setenv("NBT_AA_TLS_CERT", "lab-client.pem", 1);
    setenv("NBT_AA_TLS_KEY", "lab-client-key.pem", 1);
    setenv("NBT_AA_TLS_CA", "lab-ca.pem", 1);
    setenv("NBT_AA_TLS_PEER", "qnx-aa-lab.local", 1);
}

struct VideoFrames {
    pthread_mutex_t mutex;
    nbt::AASession* session;
    std::vector<uint64_t> tokens;
    explicit VideoFrames(nbt::AASession* s) : session(s) { pthread_mutex_init(&mutex, NULL); }
    ~VideoFrames() { pthread_mutex_destroy(&mutex); }
};
static void on_video(uint32_t, Bytes& data, size_t offset, size_t length, uint64_t, void* ctx) {
    VideoFrames* frames = static_cast<VideoFrames*>(ctx);
    require(offset <= data.size() && length <= data.size() - offset, "valid video slice");
    const uint64_t token = frames->session->currentVideoToken();
    pthread_mutex_lock(&frames->mutex);
    frames->tokens.push_back(token);
    pthread_mutex_unlock(&frames->mutex);
}
static uint64_t wait_video(VideoFrames& frames, unsigned count) {
    for (unsigned i = 0; i < 200; ++i) {
        pthread_mutex_lock(&frames.mutex);
        const uint64_t token = frames.tokens.size() >= count ? frames.tokens[count - 1] : 0;
        pthread_mutex_unlock(&frames.mutex);
        if (token) return token;
        usleep(10000);
    }
    require(false, "video callback deadline");
    return 0;
}
static void no_video_ack(int fd, unsigned ms) {
    fd_set fds; FD_ZERO(&fds); FD_SET(fd, &fds);
    struct timeval timeout = { (long)(ms / 1000), (long)((ms % 1000) * 1000) };
    require(select(fd + 1, &fds, NULL, NULL, &timeout) == 0, "video ack remains deferred");
}
static void test_video_flow() {
    setenv("NBT_AA_VIDEO_FPS", "2", 1);
    setenv("NBT_AA_VIDEO_WINDOW", "3", 1);
    nbt::AASession session;
    VideoFrames frames(&session);
    unsigned audio_calls = 0;
    session.setVideoFrameCallback(on_video, &frames);
    session.setAudioFrameCallback(on_audio, &audio_calls);
    session.setVideoAckGate(true);
    peer* server = (peer*)calloc(1, sizeof(peer));
    peer* carrier = (peer*)calloc(1, sizeof(peer));
    require(server && carrier, "allocate video phone");
    server->other = carrier; initialize(server, 1, NULL);
    int fd = begin(session); negotiate(fd, server, carrier);
    send_encrypted(fd, server, carrier, 6, msg(0x8000));
    Bytes setup = receive_encrypted(fd, server, 6);
    require(message(setup) == 0x8003 && setup.size() >= 6 && setup[4] == 0x10 && setup[5] == 3,
            "video setup advertises configured window");
    require(message(receive_encrypted(fd, server, 6)) == 0x8008, "video focus response");
    session.postVideoFocus(false);
    Bytes focus = receive_encrypted(fd, server, 6);
    require(focus.size() == 6 && message(focus) == 0x8008 && focus[2] == 8 && focus[3] == 2 &&
            focus[4] == 16 && focus[5] == 1, "keyframe request sends unrequested native focus");
    session.postVideoFocus(true);
    focus = receive_encrypted(fd, server, 6);
    require(focus.size() == 6 && message(focus) == 0x8008 && focus[2] == 8 && focus[3] == 1 &&
            focus[4] == 16 && focus[5] == 1, "keyframe request restores projected focus");
    Bytes start = msg(0x8001); start.push_back(8); start.push_back(7); start.push_back(16); start.push_back(0);
    send_encrypted(fd, server, carrier, 6, start);
    Bytes frame = msg(0); frame.resize(10, 0);
    frame.push_back(0); frame.push_back(0); frame.push_back(0); frame.push_back(1); frame.push_back(0x65);
    send_encrypted(fd, server, carrier, 6, frame);
    const uint64_t first = wait_video(frames, 1);
    send_encrypted(fd, server, carrier, 6, frame);
    const uint64_t second = wait_video(frames, 2);
    session.postVideoConsumed(second);
    no_video_ack(fd, 50);
    Bytes pcm = msg(0); pcm.resize(10, 0); pcm[9] = 42;
    pcm.push_back(0x12); pcm.push_back(0x34); pcm.push_back(0x56); pcm.push_back(0x78);
    send_encrypted(fd, server, carrier, 9, pcm);
    require(message(receive_encrypted(fd, server, 9)) == 0x8004,
            "audio remains responsive while video is gated");
    session.postVideoConsumed(first);
    require(message(receive_encrypted(fd, server, 6)) == 0x8004, "handoff releases first ack");
    no_video_ack(fd, 150);
    require(message(receive_encrypted(fd, server, 6)) == 0x8004, "second ack obeys rate limit");
    send_encrypted(fd, server, carrier, 6, frame);
    const uint64_t old = wait_video(frames, 3);
    send_encrypted(fd, server, carrier, 6, start);
    require(message(receive_encrypted(fd, server, 6)) == 0x8004, "new stream flushes old ack");
    send_encrypted(fd, server, carrier, 6, frame);
    const uint64_t fresh = wait_video(frames, 4);
    session.postVideoConsumed(old);
    no_video_ack(fd, 50);
    session.postVideoConsumed(fresh);
    require(message(receive_encrypted(fd, server, 6)) == 0x8004, "old handoff cannot release new stream ack");
    session.stop(); close(fd);
    require(audio_calls == 1, "gated video preserves audio callback");
    release(server); free(carrier);
    setenv("NBT_AA_VIDEO_FPS", "0", 1);
    nbt::AASession ungated;
    VideoFrames ungated_frames(&ungated);
    ungated.setVideoFrameCallback(on_video, &ungated_frames);
    ungated.setVideoAckGate(false);
    server = (peer*)calloc(1, sizeof(peer));
    carrier = (peer*)calloc(1, sizeof(peer));
    require(server && carrier, "allocate ungated phone");
    server->other = carrier; initialize(server, 1, NULL);
    fd = begin(ungated); negotiate(fd, server, carrier);
    send_encrypted(fd, server, carrier, 6, msg(0x8000));
    setup = receive_encrypted(fd, server, 6);
    require(message(setup) == 0x8003 && setup.size() >= 6 && setup[5] == 10, "ungated video window");
    require(message(receive_encrypted(fd, server, 6)) == 0x8008, "ungated video focus response");
    send_encrypted(fd, server, carrier, 6, start);
    send_encrypted(fd, server, carrier, 6, frame);
    require(message(receive_encrypted(fd, server, 6)) == 0x8004, "disabled flow control acks on arrival");
    ungated.stop(); close(fd);
    release(server); free(carrier);
    unsetenv("NBT_AA_VIDEO_FPS");
    unsetenv("NBT_AA_VIDEO_WINDOW");
    puts("AA_VIDEO_FLOW_OK");
}

int main() {
    alarm(90); signal(SIGPIPE, SIG_IGN); setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("NBT_BT_ADDR", "aa-bb-cc-dd-ee-ff", 1);
    nbt::SdrIdentity identity;
    identity.loadEnv();
    require(identity.btAdapterAddress == "aa-bb-cc-dd-ee-ff", "explicit Bluetooth address preserved");
    unsetenv("NBT_BT_ADDR");
    check((int)psa_crypto_init(), "PSA init");
    configure_identity();
    // Longer than our two-second negative-test deadline: EOF must come from rejection.
    setenv("NBT_RX_TIMEOUT_S", "10", 1);
    nbt::AASession session;
    unsigned audio_calls = 0;
    ReadyEvents ready;
    PhoneCalls phone_calls;
    session.setReadyCallback(on_ready, &ready);
    session.setAudioFrameCallback(on_audio, &audio_calls);
    session.setPhoneCallCallback(on_phone, &phone_calls);
    for (unsigned scenario = 0; scenario < 10; ++scenario) {
        int fd = begin(session);
        switch (scenario) {
        case 0: send_frame(fd, 0, 3, version(1, 0xffff)); break;
        case 1: send_frame(fd, 0, 3, version(2)); break;
        case 2: send_frame(fd, 0, 3, msg(2)); break;
        case 3: send_frame(fd, 0, 3, msg(3)); break;
        case 4: send_frame(fd, 0, 3, msg(5)); break;
        case 5: send_frame(fd, 9, 3, msg(0)); break;
        case 6: send_frame(fd, 32, 3, msg(0x8001)); break;
        case 7: {
            const uint8_t invalid_flags[] = {0, 0x13, 0, 8};
            send_bytes(fd, Bytes(invalid_flags, invalid_flags + sizeof(invalid_flags)));
            break;
        }
        case 8: {
            const uint8_t oversized[] = {0, 1, 0, 2, 0, 0x80, 0, 1};
            send_bytes(fd, Bytes(oversized, oversized + sizeof(oversized)));
            break;
        }
        case 9: send_frame(fd, 0, 2, version()); break;
        }
        expect_closed(session, fd);
        require(session.endReason() == (scenario < 2 ? nbt::AASession::kEndVersionRefused :
                                                       nbt::AASession::kEndProtocol),
                "version refusal and protocol rejection have distinct outcomes");
        require(ready.get() == 0, "failed setup does not report readiness");
    }
    int fd = begin(session);
    send_frame(fd, 6, 0x0b, msg(5));
    {
        const uint8_t stale_first[] = {6, 0x09, 0, 2, 0, 0, 0, 4, 0xaa, 0xbb};
        send_bytes(fd, Bytes(stale_first, stale_first + sizeof(stale_first)));
    }
    send_frame(fd, 6, 0x0a, msg(5));
    send_frame(fd, 0, 3, version());
    require(message(receive_frame(fd).data) == 3, "stale encrypted frames preserve version alignment");
    send_frame(fd, 0, 0x0b, msg(5));
    expect_closed(session, fd);
    fd = begin(session);
    {
        const uint8_t combined[] = {6, 0x0b, 0, 2, 0xaa, 0xbb,
                                    0, 3, 0, 8, 0, 2, 0, 1, 0, 7, 0, 0};
        require(write(fd, combined, sizeof(combined)) == (ssize_t)sizeof(combined),
                "write coalesced stale and version frames");
    }
    require(message(receive_frame(fd).data) == 3, "coalesced version bytes survive stale frame drain");
    send_frame(fd, 0, 0x0b, msg(5));
    expect_closed(session, fd);
    fd = begin(session);
    for (unsigned i = 0; i < 16; ++i) send_frame(fd, 6, 0x0b, msg(5));
    {
        const uint8_t header[] = {6, 0x0b, 0, 2};
        send_bytes(fd, Bytes(header, header + sizeof(header)));
    }
    expect_closed(session, fd);
    fd = begin(session);
    unsetenv("NBT_AA_TLS_CERT");
    send_frame(fd, 0, 3, version()); expect_closed(session, fd);
    require(session.endReason() == nbt::AASession::kEndTls, "TLS setup failure is distinct");
    configure_identity();
    fd = begin(session);
    send_frame(fd, 0, 3, version());
    require(message(receive_frame(fd).data) == 3, "initial ClientHello");
    send_frame(fd, 0, 3, version()); expect_closed(session, fd);
    for (unsigned malformed = 0; malformed < 2; ++malformed) {
        fd = begin(session);
        send_frame(fd, 0, 3, version());
        require(message(receive_frame(fd).data) == 3, "ClientHello before bad handshake");
        Bytes bad = msg(3);
        if (malformed) bad.resize(12, 0xff); // Impossible TLS record type/version.
        send_frame(fd, 0, 3, bad);
        expect_closed(session, fd);
    }
    {
        nbt::AASession bounded;
        bounded.setSetupTimeoutMs(750);
        fd = begin(bounded);
        send_frame(fd, 0, 3, version());
        require(message(receive_frame(fd).data) == 3, "ClientHello before setup deadline");
        const uint8_t partial[] = {0, 3};
        send_bytes(fd, Bytes(partial, partial + sizeof(partial)));
        expect_closed(bounded, fd);
        require(bounded.endReason() == nbt::AASession::kEndTimeout, "setup deadline reports timeout");
    }
    {
        nbt::AASession cancelled;
        fd = begin(cancelled);
        cancelled.stop();
        close(fd);
        require(cancelled.endReason() == nbt::AASession::kEndCancelled, "local stop is distinct from failure");
    }
    {
        int pair[2];
        require(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "high descriptor socketpair");
        int high = fcntl(pair[0], F_DUPFD, FD_SETSIZE);
        require(high >= FD_SETSIZE, "allocate descriptor above select limit");
        close(pair[0]);
        nbt::AASession bounded;
        require(bounded.start(high), "start with high descriptor");
        require(message(receive_frame(pair[1]).data) == 1, "version request before descriptor rejection");
        expect_closed(bounded, pair[1]);
        require(bounded.endReason() == nbt::AASession::kEndTransport, "high descriptor fails safely");
    }
    puts("AA_PROTOCOL_NEGATIVE_OK cases=12");

    // Reuse the SAME session object after both failed and fully authenticated sessions.
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        setenv("NBT_SDR_DROP", scenario == 0 ? "2,4" : "none", 1);
        setenv("NBT_AA_BROWSE", scenario == 1 ? "1" : "0", 1);
        peer* server = (peer*)calloc(1, sizeof(peer));
        peer* carrier = (peer*)calloc(1, sizeof(peer));
        require(server && carrier, "allocate phone");
        server->other = carrier; initialize(server, 1, NULL);
        fd = begin(session); negotiate(fd, server, carrier);
        require(ready.get() == scenario, "TLS alone does not report readiness");
        send_encrypted(fd, server, carrier, 0, msg(5));
        Bytes discovery = receive_encrypted(fd, server, 0);
        require(message(discovery) == 6 && discovery.size() > 100, "encrypted service discovery body");
        const uint32_t secondary = (1u << nbt::AA_CH_CLUSTER_VIDEO) | (1u << nbt::AA_CH_CLUSTER_INPUT) |
                                   (1u << nbt::AA_CH_AUX_VIDEO) | (1u << nbt::AA_CH_AUX_INPUT);
        const uint32_t channels = discovery_channels(discovery);
        require((channels & secondary) == (scenario == 0 ? 0u : secondary),
                "secondary display and input endpoints are advertised together");
        require(channels & (1u << nbt::AA_CH_MAIN_INPUT), "main input remains advertised");
        require(channels & (1u << nbt::AA_CH_MICROPHONE), "microphone remains advertised");
        require(!(channels & (1u << 18)), "unattached car local media is not advertised");
        require(((channels >> nbt::AA_CH_MEDIA_BROWSER) & 1u) == (scenario == 1 ? 1u : 0u),
                "media browser probe is advertised only when enabled");
        wait_ready(ready, scenario + 1);
        if (scenario == 0) {
            send_encrypted(fd, server, carrier, 0, msg(5));
            require(message(receive_encrypted(fd, server, 0)) == 6, "duplicate discovery response");
            send_encrypted(fd, server, carrier, nbt::AA_CH_MAIN_INPUT, msg(0x8002));
            require(message(receive_encrypted(fd, server, nbt::AA_CH_MAIN_INPUT)) == 0x8003, "main input binds");
            send_frame(fd, 0, 3, msg(11));
            require(message(receive_frame(fd).data) == 12, "binding handler finished before posting input");
            session.postRelativeEvent(nbt::AAK_ROTARY_CONTROLLER, -1);
            require(input_event_has_field(receive_encrypted(fd, server, nbt::AA_CH_MAIN_INPUT), 6),
                    "rotary event reaches the phone on the bound main channel");
            session.postKeyEvent(nbt::AAK_DPAD_CENTER, true);
            require(input_event_has_field(receive_encrypted(fd, server, nbt::AA_CH_MAIN_INPUT), 4),
                    "button event reaches the phone on the bound main channel");
            Bytes pcm = msg(0); pcm.resize(10, 0); pcm[9] = 42;
            pcm.push_back(0x12); pcm.push_back(0x34); pcm.push_back(0x56); pcm.push_back(0x78);
            send_encrypted(fd, server, carrier, 9, pcm);
            require(message(receive_encrypted(fd, server, 9)) == 0x8004, "media acknowledgment");
            Bytes phone = msg(0x8001);
            phone.push_back(0x0a); phone.push_back(2); phone.push_back(8); phone.push_back(4);
            send_encrypted(fd, server, carrier, 11, phone);
            phone.back() = 3;
            send_encrypted(fd, server, carrier, 11, phone);
            Bytes ping = msg(11); ping.push_back(8); ping.push_back(123);
            send_frame(fd, 0, 3, ping);
            Frame pong = receive_frame(fd); ping[1] = 12;
            require(pong.channel == 0 && pong.flags == 3 && pong.data == ping, "ping timestamp echo");
            require(ready.get() == 1, "duplicate discovery reports readiness once");
            pthread_mutex_lock(&phone_calls.mutex);
            require(phone_calls.count == 2 && phone_calls.active == 1 && !phone_calls.in_call,
                    "phone status dispatched without AV response");
            pthread_mutex_unlock(&phone_calls.mutex);

            const Bytes sensor_ok = {0x80, 0x02, 0x08, 0x00};
            const unsigned ack_only_sensors[] = {1, 2, 3, 7, 8};
            for (unsigned i = 0; i < sizeof(ack_only_sensors) / sizeof(ack_only_sensors[0]); ++i) {
                const Bytes request = {0x80, 0x01, 0x08, static_cast<uint8_t>(ack_only_sensors[i])};
                send_encrypted(fd, server, carrier, 1, request);
                require(receive_encrypted(fd, server, 1) == sensor_ok, "unfed car sensor is acknowledged");
            }
            const Bytes mic_open = {0x80, 0x05, 0x08, 0x01};
            const Bytes mic_ok = {0x80, 0x06, 0x08, 0x00, 0x10, 0x00};
            send_encrypted(fd, server, carrier, nbt::AA_CH_MICROPHONE, mic_open);
            require(receive_encrypted(fd, server, nbt::AA_CH_MICROPHONE) == mic_ok,
                    "microphone open is acknowledged without sending PCM");
            const Bytes mic_close = {0x80, 0x05, 0x08, 0x00};
            send_encrypted(fd, server, carrier, nbt::AA_CH_MICROPHONE, mic_close);
            const Bytes gps_start = {0x80, 0x01, 0x08, 21};
            const Bytes gps_empty = {0x80, 0x03, 0xaa, 0x01, 0x02, 0x08, 0x00};
            send_encrypted(fd, server, carrier, 1, gps_start);
            require(receive_encrypted(fd, server, 1) == sensor_ok, "satellite sensor start acknowledged");
            require(receive_encrypted(fd, server, 1) == gps_empty, "initial satellite count is zero");
            require(receive_encrypted(fd, server, 1) == gps_empty, "zero satellite count repeats");

            send_encrypted(fd, server, carrier, 0, msg(15));
            require(message(receive_encrypted(fd, server, 0)) == 16, "clean ByeBye response");
        } else if (scenario == 1) {
            send_encrypted(fd, server, carrier, 0, msg(5), true);
        } else if (scenario == 2) {
            send_frame(fd, 0, 3, msg(3)); // No second authentication notification.
        } else {
            send_frame(fd, 0, 3, msg(5)); // Applications require authenticated encryption.
        }
        expect_closed(session, fd);
        if (scenario == 0)
            require(session.endReason() == nbt::AASession::kEndPeerExit, "phone ByeBye is a normal exit");
        release(server); free(carrier);
    }
    unsetenv("NBT_SDR_DROP");
    unsetenv("NBT_AA_BROWSE");
    require(audio_calls == 1, "only authenticated PCM delivered");
    puts("AA_PROTOCOL_SIMULATOR_OK handshakes=4 discovery=4 PCM=1 phone-status ping bye tamper repeated-auth plaintext-rejection reconnect");
    test_video_flow();
    return 0;
}
