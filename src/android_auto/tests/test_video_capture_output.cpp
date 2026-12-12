// Exercise the real media callbacks and writer without the QNX session or USB.
#include "../aa_video_capture.cpp"

namespace aa_audio {
bool setup(nbt::AASession&) { abort(); }
void shutdown() { abort(); }
void setVolume(int) { abort(); }
}
namespace nbt { namespace mediaout {
void setConsumedCallback(ConsumedFn, void*) { abort(); }
bool start(const char*) { abort(); }
void stop() { abort(); }
void onAudio(uint8_t, const uint8_t*, size_t) { abort(); }
void onState(uint8_t, bool, uint32_t, uint32_t) { abort(); }
void setVolume(int) { abort(); }
} }

namespace {

const uint8_t kConfig[] = {0, 0, 0, 1, 0x67, 0x42, 0, 0x1f, 0, 0, 0, 1, 0x68, 0xab};
const uint8_t kFrame[] = {0, 0, 0, 1, 0x41, 0xaa};

void feed_video(const uint8_t* p, size_t n, uint64_t pts, Capture* c)
{
    std::vector<uint8_t> buf(p, p + n);
    video(0, buf, 0, n, pts, c);
}

void require(bool ok, const char* message)
{
    if (!ok) {
        fprintf(stderr, "Capture output: %s\n", message);
        exit(1);
    }
}

void expect_bytes(int fd, const void* data, size_t size)
{
    const uint8_t* expected = static_cast<const uint8_t*>(data);
    uint8_t buf[4096];
    while (size) {
        ssize_t got = read(fd, buf, size < sizeof(buf) ? size : sizeof(buf));
        require(got > 0, "missing output bytes");
        require(memcmp(buf, expected, got) == 0, "unexpected output bytes");
        expected += got;
        size -= got;
    }
}

void expect_end(int fd)
{
    uint8_t byte;
    require(read(fd, &byte, 1) == 0, "unexpected trailing output");
    close(fd);
}

void test_diagnostic_capture()
{
    int data[2], index[2];
    require(pipe(data) == 0 && pipe(index) == 0, "open capture pipes");
    Capture c;
    c.data = data[1];
    c.index = index[1];
    config(kConfig, sizeof(kConfig), &c);
    feed_video(kFrame, sizeof(kFrame), 42, &c);
    require(!c.error, "capture rejected valid media");
    const uint8_t invalid[] = {0xff, 0, 0, 1, 0x41, 0xaa};
    feed_video(invalid, sizeof(invalid), 43, &c);
    require(c.error, "capture accepted non-Annex-B media");

    close(data[1]);
    close(index[1]);
    expect_bytes(data[0], kConfig, sizeof(kConfig));
    expect_bytes(data[0], kFrame, sizeof(kFrame));
    const char csv[] = "config,0,0,0,14\nframe,0,42,14,6\n";
    expect_bytes(index[0], csv, sizeof(csv) - 1);
    expect_end(data[0]);
    expect_end(index[0]);
}

void test_session_readiness()
{
    Capture c;
    require(!session_ready_delivered(&c, 100), "USB output alone is not session readiness");
    session_ready(100, &c);
    require(!session_ready_delivered(&c, 99), "partial USB output is not readiness");
    require(session_ready_delivered(&c, 100), "discovery response delivered before readiness");
    require(!setup_timed_out(1000, 35999, false), "setup is allowed before its deadline");
    require(setup_timed_out(1000, 36000, false), "setup fails after its deadline");
    require(!setup_timed_out(1000, 36000, true), "established sessions are not setup limited");
    require(setup_timed_out(1000, -1, false), "clock failure cannot leave setup unbounded");
    require(!session_stable(1000, 30999, true) && session_stable(1000, 31000, true) &&
            !session_stable(1000, 31000, false) && !session_stable(1000, -1, true),
            "only a sustained authenticated session resets recovery budget");
    require(capture_end_event(false, true, true, false, nbt::AASession::kEndCancelled) ==
            NBT_CAPTURE_END_REMOVED, "USB removal is distinct from cancellation");
    require(capture_end_event(true, false, true, false, nbt::AASession::kEndTransport) ==
            NBT_CAPTURE_END_CANCELLED, "local cancellation does not trigger stale recovery");
    require(capture_end_event(false, false, false, false, nbt::AASession::kEndTls) ==
            NBT_CAPTURE_END_TLS, "TLS failure remains distinct");
    require(capture_end_event(false, false, true, true, nbt::AASession::kEndClockInvalid) ==
            NBT_CAPTURE_END_CLOCK, "a bad-clock rejection takes precedence over setup transport errors");
    require(capture_end_event(false, true, true, true, nbt::AASession::kEndClockInvalid) ==
            NBT_CAPTURE_END_REMOVED, "observed removal takes precedence over a bad clock");
    require(capture_end_event(false, false, false, false, nbt::AASession::kEndPeerVerification) ==
            NBT_CAPTURE_END_PEER_VERIFICATION, "peer verification failure remains distinct");
    require(capture_end_event(false, false, true, false, nbt::AASession::kEndPeerVerification) ==
            NBT_CAPTURE_END_PEER_VERIFICATION, "verification failure is never recovered as a transport failure");
}

void expect_live_output(Capture& c, const std::vector<uint8_t>& expected)
{
    int data[2];
    require(pipe(data) == 0 && fcntl(data[1], F_SETFL, O_NONBLOCK) == 0, "open nonblocking writer pipe");
    c.data = data[1];
    pthread_t writer;
    require(pthread_create(&writer, 0, live_writer, &c) == 0, "start live writer");
    expect_bytes(data[0], expected.data(), expected.size());

    pthread_mutex_lock(&c.queue.m);
    c.queue.stop = true;
    pthread_cond_signal(&c.queue.cv);
    pthread_mutex_unlock(&c.queue.m);
    require(pthread_join(writer, 0) == 0, "stop live writer");
    require(!c.error && c.queue.items.empty(), "live writer did not drain expected media");
    close(data[1]);
    expect_end(data[0]);
}

void test_padded_queue_budget()
{
    Capture c;
    c.live = true;
    const size_t large = 2 * 1024 * 1024;
    const size_t tail = kLiveBudget - large - 12;
    std::vector<uint8_t> frame(large, 0xaa);
    memcpy(frame.data(), kFrame, sizeof(kFrame));
    feed_video(frame.data(), large, 1, &c);
    feed_video(frame.data(), tail, 2, &c);

    // Twelve bytes remain: a six-byte frame fits only without its 24-byte padded size.
    feed_video(kFrame, sizeof(kFrame), 3, &c);
    require(c.queue.bytes == large + tail && c.queue.dropping && c.queue.dropped == 1,
            "drop dependent frame that only fits before padding");

    const uint8_t idr[] = {0, 0, 0, 1, 0x65, 0xaa};
    feed_video(idr, sizeof(idr), 4, &c);
    require(!c.queue.dropping && c.queue.dropped == 2 && c.queue.items.size() == 2 &&
            c.queue.bytes == tail + 24 && c.queue.items.back().data[4] == 0x65,
            "evict enough backlog to queue the padded keyframe within budget");
}

void test_live_stream()
{
    Capture c;
    c.live = true;
    config(kConfig, sizeof(kConfig), &c);
    feed_video(kFrame, sizeof(kFrame), 42, &c);
    require(c.frames == 1 && c.received == 1 && c.configs == 1 && c.bytes == sizeof(kFrame) + sizeof(kConfig),
            "live summary counts source frames, configs and unpadded bytes");

    const uint8_t padded_frame[] = {
        0, 0, 0, 1, 0x41, 0xaa, 0, 0, 0, 1, 0x0c,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x80
    };
    std::vector<uint8_t> expected(kConfig, kConfig + sizeof(kConfig));
    expected.insert(expected.end(), padded_frame, padded_frame + sizeof(padded_frame));
    expect_live_output(c, expected);
}

void test_trailing_delimiter()
{
    Capture c;
    c.live = true;
    c.trailing_aud = true;
    config(kConfig, sizeof(kConfig), &c);
    const uint8_t picture[] = {
        0, 0, 0, 1, 0x09, 0x10,
        0, 0, 0, 1, 0x41, 0xaa
    };
    feed_video(picture, sizeof(picture), 42, &c);
    require(c.frames == 1 && c.queue.items.size() == 2 && c.queue.bytes == sizeof(kConfig) + 24,
            "delimiter fits inside the padded frame without an extra queue item");
    const uint8_t expected_frame[] = {
        0, 0, 0, 1, 0x41, 0xaa,
        0, 0, 0, 1, 0x0c, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x80,
        0, 0, 0, 1, 0x09, 0xf0
    };
    std::vector<uint8_t> expected(kConfig, kConfig + sizeof(kConfig));
    expected.insert(expected.end(), expected_frame, expected_frame + sizeof(expected_frame));
    expect_live_output(c, expected);
}

void test_live_recovery()
{
    Capture c;
    c.live = true;
    // Hold off the writer so the second large dependent frame overflows the queue.
    std::vector<uint8_t> frame(2 * 1024 * 1024, 0xaa);
    memcpy(frame.data(), kFrame, sizeof(kFrame));
    feed_video(frame.data(), frame.size(), 1, &c);
    feed_video(frame.data(), frame.size(), 2, &c);
    feed_video(kFrame, sizeof(kFrame), 3, &c);
    frame[4] = 0x65;
    feed_video(frame.data(), frame.size(), 4, &c);
    require(c.frames == 4 && c.bytes == 3 * frame.size() + sizeof(kFrame),
            "live source count includes frames dropped by the queue");
    expect_live_output(c, frame);
}

void test_drop_keyframe_request()
{
    Capture c;
    c.live = true;
    KeyframeAsk ask;
    std::vector<uint8_t> frame(2 * 1024 * 1024, 0xaa);
    memcpy(frame.data(), kFrame, sizeof(kFrame));
    feed_video(frame.data(), frame.size(), 1, &c);
    feed_video(frame.data(), frame.size(), 2, &c);
    require(c.queue.dropping && c.queue.keyframe_wanted, "queue overflow requests a keyframe");
    require(keyframe_step(&c, ask, 4999, false, true) == KeyframeAsk::none, "no ask before session settles");
    require(keyframe_step(&c, ask, 5000, false, false) == KeyframeAsk::none, "no ask while iDrive owns focus");
    require(keyframe_step(&c, ask, 5100, true, true) == KeyframeAsk::focus_off, "lost frame asks phone");
    require(!c.queue.keyframe_wanted, "one request consumes the recorded drop");
    require(keyframe_step(&c, ask, 5599, true, true) == KeyframeAsk::none, "focus gap is at least 500 ms");
    require(keyframe_step(&c, ask, 7000, false, false) == KeyframeAsk::none, "don't restore over iDrive");
    require(keyframe_step(&c, ask, 7100, true, true) == KeyframeAsk::focus_on, "restore after iDrive returns");
    feed_video(kFrame, sizeof(kFrame), 3, &c);
    require(keyframe_step(&c, ask, 15099, true, true) == KeyframeAsk::none, "requests limited to one per 10 s");
    require(keyframe_step(&c, ask, 15100, true, true) == KeyframeAsk::focus_off, "continued drops retry");
    ask.restored();
    require(keyframe_step(&c, ask, 15600, true, true) == KeyframeAsk::none,
            "an external focus restore cancels the pending half");
    feed_video(kFrame, sizeof(kFrame), 4, &c);
    const uint8_t idr[] = {0, 0, 0, 1, 0x65, 0xaa};
    feed_video(idr, sizeof(idr), 5, &c);
    require(!c.queue.keyframe_wanted && keyframe_step(&c, ask, 26000, true, true) == KeyframeAsk::none,
            "natural IDR cancels an unneeded request");
    feed_video(frame.data(), frame.size(), 6, &c);
    require(c.queue.keyframe_wanted, "another overflow records another request");
    pause_live_writer(&c);
    require(!c.queue.keyframe_wanted && keyframe_step(&c, ask, 36000, true, true) == KeyframeAsk::none,
            "decoder restart clears pending drop and prevents competing focus cycles");

    KeyframeAsk clock_failure;
    require(clock_failure.step(100, true, true, true) == KeyframeAsk::focus_off, "start focus cycle");
    require(clock_failure.step(-1, false, false, false) == KeyframeAsk::none, "clock failure respects iDrive focus");
    require(clock_failure.step(-1, false, false, true) == KeyframeAsk::focus_on,
            "clock failure does not strand phone in native focus");
}

void test_video_ack_queue()
{
    nbt::AASession session;
    Capture c;
    c.live = true;
    c.session = &session;
    config(kConfig, sizeof(kConfig), &c);
    session.token = 1;
    feed_video(kFrame, sizeof(kFrame), 1, &c);
    require(session.consumed.empty(), "queued frame is not acknowledged before handoff");
    session.token = 2;
    c.queue.paused = true;
    feed_video(kFrame, sizeof(kFrame), 2, &c);
    c.queue.paused = false;
    require(session.consumed.size() == 1 && session.consumed[0] == 2, "dropped frame reports its own token");

    std::vector<uint8_t> expected(kConfig, kConfig + sizeof(kConfig));
    const uint8_t padded_frame[] = {
        0, 0, 0, 1, 0x41, 0xaa, 0, 0, 0, 1, 0x0c,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x80
    };
    expected.insert(expected.end(), padded_frame, padded_frame + sizeof(padded_frame));
    expect_live_output(c, expected);
    require(session.consumed.size() == 2 && session.consumed[1] == 1, "writer reports handed-off frame, not config");

    Capture recovery;
    recovery.live = true;
    recovery.session = &session;
    session.token = 3;
    feed_video(kFrame, sizeof(kFrame), 3, &recovery);
    session.token = 4;
    feed_video(kFrame, sizeof(kFrame), 4, &recovery);
    pause_live_writer(&recovery);
    require(session.consumed.size() == 4 && session.consumed[2] == 3 && session.consumed[3] == 4,
            "recovery pause reports all discarded frames");
}

void wait_video_status(const char* path, const char* token, unsigned expected, const char* wanted)
{
    for (unsigned i = 0; i < 500; ++i) {
        unsigned generation;
        char state[32];
        if (video_recovery_read(path, token, &generation, state, sizeof(state)) &&
            generation == expected && !strcmp(state, wanted))
            return;
        usleep(10000);
    }
    require(false, "video recovery status timed out");
}

void test_fifo_reconnect()
{
    char directory[] = "/tmp/nbt-video-recovery-XXXXXX";
    require(mkdtemp(directory) != 0, "create video recovery directory");
    const std::string base(directory);
    const std::string fifo = base + "/video.fifo";
    const std::string control = base + "/control";
    const std::string status = base + "/status";
    require(mkfifo(fifo.c_str(), 0600) == 0, "create video FIFO");
    int reader_fd = open(fifo.c_str(), O_RDONLY | O_NONBLOCK);
    require(reader_fd >= 0, "open first FIFO reader");
    Capture c;
    c.live = true;
    c.live_fifo = fifo.c_str();
    c.video_control = control.c_str();
    c.video_status = status.c_str();
    c.video_token = "test-session";
    c.data = open(fifo.c_str(), O_WRONLY | O_NONBLOCK);
    require(c.data >= 0, "open FIFO writer");
    pthread_t writer;
    require(pthread_create(&writer, 0, live_writer, &c) == 0, "start recovery writer");
    config(kConfig, sizeof(kConfig), &c);
    close(reader_fd);
    feed_video(kFrame, sizeof(kFrame), 1, &c);
    wait_video_status(status.c_str(), c.video_token.c_str(), 0, "fault");
    require(!c.error, "FIFO reader loss must not end the session");
    require(video_recovery_publish(control.c_str(), "old-session", 1, "pause"), "publish stale request");
    usleep(150000);
    unsigned generation;
    char state[32];
    require(video_recovery_read(status.c_str(), c.video_token.c_str(), &generation, state, sizeof(state)) &&
            generation == 0 && !strcmp(state, "fault"), "ignore stale session");
    require(video_recovery_publish(control.c_str(), c.video_token.c_str(), 1, "pause"), "request pause");
    wait_video_status(status.c_str(), c.video_token.c_str(), 1, "paused");
    reader_fd = open(fifo.c_str(), O_RDONLY | O_NONBLOCK);
    require(reader_fd >= 0, "open replacement FIFO reader");
    require(video_recovery_publish(control.c_str(), c.video_token.c_str(), 1, "ready"), "mark decoder ready");
    wait_video_status(status.c_str(), c.video_token.c_str(), 1, "opened");
    feed_video(kFrame, sizeof(kFrame), 2, &c);
    usleep(100000);
    uint8_t byte;
    require(read(reader_fd, &byte, 1) < 0 && errno == EAGAIN, "dependent frame must not restart decoder");

    KeyframeAsk ask;
    require(ask.step(1000, true, true, true) == KeyframeAsk::focus_off &&
            ask.step(1500, false, true, true) == KeyframeAsk::focus_on,
            "a prior drop request starts the cooldown");
    require(keyframe_step(&c, ask, 1600, false, false) == KeyframeAsk::none,
            "recovery must not steal focus while the page is hidden");
    require(keyframe_step(&c, ask, 1700, false, true) == KeyframeAsk::focus_off,
            "recovery requests a keyframe despite the drop cooldown and disabled drop requests");
    require(keyframe_step(&c, ask, 2199, false, true) == KeyframeAsk::none,
            "recovery keeps the focus gap");
    require(keyframe_step(&c, ask, 2200, false, false) == KeyframeAsk::none,
            "recovery must not restore projection over iDrive");
    require(keyframe_step(&c, ask, 2300, false, true) == KeyframeAsk::focus_on,
            "recovery restores projection to solicit a fresh keyframe");
    require(keyframe_step(&c, ask, 2400, false, true) == KeyframeAsk::none,
            "waiting for the keyframe does not start another focus cycle");

    const uint8_t idr[] = {0, 0, 0, 1, 0x65, 0xaa};
    feed_video(idr, sizeof(idr), 3, &c);
    wait_video_status(status.c_str(), c.video_token.c_str(), 1, "running");
    expect_bytes(reader_fd, kConfig, sizeof(kConfig));
    const uint8_t padded_idr[] = {
        0, 0, 0, 1, 0x65, 0xaa, 0, 0, 0, 1, 0x0c,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x80
    };
    expect_bytes(reader_fd, padded_idr, sizeof(padded_idr));
    pthread_mutex_lock(&c.queue.m);
    c.queue.stop = true;
    pthread_cond_signal(&c.queue.cv);
    pthread_mutex_unlock(&c.queue.m);
    require(pthread_join(writer, 0) == 0, "join recovery writer");
    close(c.data);
    close(reader_fd);
    unlink(fifo.c_str());
    unlink(control.c_str());
    unlink(status.c_str());
    require(rmdir(directory) == 0, "remove recovery directory");
}

void test_socket_backpressure()
{
    int pair[2], size = 4096;
    require(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "open handoff pair");
    require(setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof(size)) == 0, "limit handoff buffer");
    require(fcntl(pair[0], F_SETFL, O_NONBLOCK) == 0, "set handoff nonblocking");
    Capture c;
    c.socket = pair[0];
    std::vector<uint8_t> data(65536, 0xa5);
    long long start = now_ms();
    require(!write_session_socket(&c, &data[0], data.size()), "stalled handoff must fail");
    require(now_ms() - start >= 1800 && now_ms() - start < 4000, "handoff is bounded");
    close(pair[0]);
    close(pair[1]);
}

struct FakeBulkIn {
    Capture* capture;
    unsigned calls;
    bool stop_during_transfer;
    bool oversize;
};

int fake_bulk_in(void* context, int input, unsigned char* bytes, unsigned* size)
{
    FakeBulkIn* usb = static_cast<FakeBulkIn*>(context);
    require(input == 1, "reader requested bulk IN");
    require(*size == 16384, "reader requested the selected bulk IN size");
    if (usb->oversize) {
        ++usb->calls;
        ++*size;
        return 1;
    }
    if (usb->stop_during_transfer) {
        pthread_mutex_lock(&usb->capture->mutex);
        usb->capture->stop_reader = true;
        pthread_mutex_unlock(&usb->capture->mutex);
        ++usb->calls;
        return 0;
    }
    switch (++usb->calls) {
    case 1:
    case 2:
        *size = 0;
        return 1;
    case 3:
        bytes[0] = 0xa5;
        *size = 1;
        return 1;
    default:
        bytes[0] = 0xb6;
        *size = 1; // A failure is fatal even if it reports partial data.
        return 0;
    }
}

void test_bulk_reader(bool stop_during_transfer, bool oversize = false)
{
    int pair[2];
    require(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "open capture socket pair");
    Capture c;
    c.read_size = 16384;
    FakeBulkIn usb = {&c, 0, stop_during_transfer, oversize};
    c.transport = &usb;
    c.transfer = fake_bulk_in;
    c.socket = pair[0];
    reader(&c);
    if (stop_during_transfer) {
        require(usb.calls == 1 && !c.reader_error, "shutdown starts no new reads and does not report a pump failure");
    } else if (oversize) {
        require(usb.calls == 1 && c.reader_error && strcmp(c.reader_error, "usb_in_invalid_size") == 0,
                "completion exceeding the submitted read size is rejected");
    } else {
        require(usb.calls == 4 && c.reader_error && strcmp(c.reader_error, "usb_in") == 0,
                "read through empty packets, then stop without replaying a failed transfer");
        const uint8_t expected[] = {0xa5};
        expect_bytes(pair[1], expected, sizeof(expected));
    }
    expect_end(pair[1]);
    close(pair[0]);
}

void fake_snapshot(void* context)
{
    const char* path = static_cast<const char*>(context);
    require(access(path, F_OK) != 0, "transport snapshot precedes stall marker");
    puts("TEST_TRANSPORT_SNAPSHOT");
}

struct SnapshotWorker {
    Capture* capture;
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    bool started, release;
};

void* snapshot_worker(void* context)
{
    SnapshotWorker* worker = static_cast<SnapshotWorker*>(context);
    bridge_begin(worker->capture, worker->capture->usb_in_started);
    pthread_mutex_lock(&worker->mutex);
    worker->started = true;
    pthread_cond_signal(&worker->condition);
    while (!worker->release)
        pthread_cond_wait(&worker->condition, &worker->mutex);
    pthread_mutex_unlock(&worker->mutex);
    bridge_end(worker->capture, worker->capture->max_usb_in_ms, worker->capture->usb_in_started);
    return 0;
}

void test_stall_snapshot()
{
    char path[] = "/tmp/nbt-stall-test-XXXXXX";
    int marker = mkstemp(path);
    require(marker >= 0, "create stall test path");
    close(marker);
    unlink(path);
    int output[2];
    require(pipe(output) == 0, "open snapshot output");
    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    require(saved >= 0 && dup2(output[1], STDOUT_FILENO) >= 0, "redirect snapshot output");
    close(output[1]);
    Capture c;
    SnapshotWorker worker = {&c, PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false, false};
    pthread_t thread;
    require(pthread_create(&thread, 0, snapshot_worker, &worker) == 0, "start snapshot worker");
    pthread_mutex_lock(&worker.mutex);
    while (!worker.started)
        pthread_cond_wait(&worker.condition, &worker.mutex);
    pthread_mutex_unlock(&worker.mutex);
    report_stall(&c, fake_snapshot, path, path);
    pthread_mutex_lock(&worker.mutex);
    worker.release = true;
    pthread_cond_signal(&worker.condition);
    pthread_mutex_unlock(&worker.mutex);
    require(pthread_join(thread, 0) == 0, "join snapshot worker");
    pthread_cond_destroy(&worker.condition);
    pthread_mutex_destroy(&worker.mutex);
    require(access(path, F_OK) == 0, "stall marker created after snapshot");
    unlink(path);
    require(dup2(saved, STDOUT_FILENO) >= 0, "restore snapshot output");
    close(saved);
    char text[1024];
    ssize_t n = read(output[0], text, sizeof(text) - 1);
    require(n > 0, "snapshot output exists");
    text[n] = 0;
    close(output[0]);
    require(strstr(text, "AA_CAPTURE_BRIDGE_SNAPSHOT") && strstr(text, "TEST_TRANSPORT_SNAPSHOT"),
            "both bridge and transport snapshots are emitted");
    require(!strstr(text, "usb_in_inflight_ms=-1"), "snapshot includes the active read duration");
}

void test_focus_handoff()
{
    char path[] = "/tmp/nbt-focus-test-XXXXXX";
    int fd = mkstemp(path);
    require(fd >= 0, "create focus test path");
    close(fd);
    unlink(path);

    Capture c;
    focus_request(true, 1, &c);
    require(!c.native_focus_pending, "projected focus must not request iDrive");
    focus_request(false, 1, &c);
    require(c.native_focus_pending, "native focus callback must queue a handoff");

    FocusHandoff h;
    int shown = 1;
    require(!h.request(1000, true, path) && access(path, F_OK) == 0, "request iDrive");
    require(!h.request(1100, true, path), "repeated request while pending");
    require(!h.tick(1500, true, shown, path), "do not refocus before iDrive is visible");
    require(!h.tick(1600, false, shown, path), "wait for overlay to hide");
    require(!h.tick(2099, false, shown, path), "honor overlay hide delay");
    require(!h.tick(2100, false, shown, path) && !h.pending && shown == 0 &&
            access(path, F_OK) != 0, "keep native focus after hiding");

    require(!h.request(3000, true, path), "request second handoff");
    require(!h.tick(6999, true, shown, path), "wait for HMI within deadline");
    require(h.tick(7000, true, shown, path) && !h.pending && access(path, F_OK) != 0,
            "restore projection after failed handoff");
    require(!h.request(7100, true, path), "request slow handoff");
    require(!h.tick(11000, false, shown, path), "late HMI transition still waits for overlay");
    require(!h.tick(11500, false, shown, path) && !h.pending && shown == 0,
            "keep native focus after delayed overlay hide");
    shown = 1;
    require(!h.request(9000, true, path), "request before quick reopen");
    require(!h.tick(9100, false, shown, path), "observe hidden page");
    require(h.tick(9200, true, shown, path) && shown == 1, "restore focus on quick reopen");
    require(h.request(10000, true, "/nonexistent/nbt-focus-test/request"), "restore focus on signal failure");
    require(!h.pending, "signal failure must not leave a pending handoff");
    require(h.request(-1, true, path), "restore focus if the monotonic clock fails");
}

void test_page_focus()
{
    nbt::AASession session;
    KeyframeAsk ask;
    int shown = 1;
    require(!post_page_focus(session, ask, shown, true), "unchanged visible page");
    require(post_page_focus(session, ask, shown, false), "hide pauses video");
    require(!post_page_focus(session, ask, shown, false), "repeated hide does not resend");
    require(post_page_focus(session, ask, shown, true), "show restores video");
    require(!post_page_focus(session, ask, shown, true), "repeated show does not resend");
    require(session.videoFocus.size() == 2 && !session.videoFocus[0] && session.videoFocus[1],
            "native then projected focus");
}

} // namespace

int main()
{
    alarm(25);
    signal(SIGPIPE, SIG_IGN);
    require(setenv("NBT_AA_PAD", "24", 1) == 0, "set test padding");
    test_session_readiness();
    test_diagnostic_capture();
    test_live_stream();
    test_trailing_delimiter();
    test_live_recovery();
    test_drop_keyframe_request();
    test_video_ack_queue();
    test_fifo_reconnect();
    test_socket_backpressure();
    test_padded_queue_budget();
    test_bulk_reader(false);
    test_bulk_reader(true);
    test_bulk_reader(false, true);
    test_stall_snapshot();
    test_focus_handoff();
    test_page_focus();
    puts("Capture output OK: diagnostic index, live bytes, backpressure, USB reader, and focus handoff");
    return 0;
}
