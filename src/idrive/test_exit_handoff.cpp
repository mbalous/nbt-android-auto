// Exercise the plugin's actual poller and checker with a private fake RAM filesystem and HMI.
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include <spawn.h>
#include <signal.h>
#include <pthread.h>
#include <new>
#include <stdarg.h>
#include <stdint.h>
#include <string>
#include <vector>

#define NBT_IMAGE_ABI_HPP
#define NBT_OPEN_TOOLCHAIN
#define NBT_HOST_TEST
#define NBT_QNX_SPAWN_COMPAT_H
#define SPAWN_SETGROUP 1
#define SPAWN_SETSIGDEF 2
#define SPAWN_SETSIGMASK 4
#define SPAWN_NOZOMBIE 8
#define SPAWN_NEWPGROUP 0
struct inheritance { int flags; pid_t pgroup; sigset_t sigmask, sigdefault; };
static pid_t spawn(const char*, int, const int*, const struct inheritance*, char* const[], char* const[])
{
    abort();
}
namespace bmw {
template<class T> class BasicString {
public:
    explicit BasicString(const T* p) : data_(p) {}
    BasicString(const BasicString& other) : data_(other.data_) {}
private:
    const T* data_;
};
class Runnable {
public:
    virtual ~Runnable() {}
    virtual void run() = 0;
};
}

static std::string test_dir;
static std::string test_path(const char* path)
{
    const char prefix[] = "/fs/ram3/";
    const char persist[] = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/";
    if (strncmp(path, persist, sizeof(persist)-1) == 0) return test_dir + "/" + (path + sizeof(persist)-1);
    return strncmp(path, prefix, sizeof(prefix)-1) == 0 ? test_dir + "/" + (path + sizeof(prefix)-1) : path;
}
static int test_open(const char* path, int flags, ...)
{
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    return open(test_path(path).c_str(), flags, mode);
}
static int test_unlink(const char* path) { return unlink(test_path(path).c_str()); }
static int test_access(const char* path, int mode) { return access(test_path(path).c_str(), mode); }
static int test_stat(const char* path, struct stat* st) { return stat(test_path(path).c_str(), st); }
static int test_rename(const char* from, const char* to) { return rename(test_path(from).c_str(), test_path(to).c_str()); }
#define open test_open
#define unlink test_unlink
#define access test_access
#define stat(path, st) test_stat(path, st)
#define rename test_rename
#include "aa_entry_plugin.cpp"
#undef open
#undef unlink
#undef access
#undef stat
#undef rename

static std::vector<unsigned> events;
static std::vector<bool> fullscreen;
namespace bmw {
class IDispatcher {};
class Bundle {};
PluginApp::PluginApp(IDispatcher&, BasicString<char>, const Bundle&, const Bundle&) {}
PluginApp::~PluginApp() {}
void PluginApp::post(Runnable*, unsigned) {}
void PluginApp::triggerEvent(unsigned event) { events.push_back(event); }
void PluginApp::updateModel(unsigned, int) {}
void PluginApp::updateModel(unsigned, const TextID&) {}
void PluginApp::cdsAddPropertyChangedEventHandler(BasicString<char>&, unsigned, const CdsDelegate&) { abort(); }
void PluginApp::addHandler(unsigned, unsigned, const ActionDelegate&) { abort(); }
void PluginApp::addHandler(unsigned, const ActionDelegate&) { abort(); }
void PluginApp::setProperty(unsigned component, unsigned property, const Parcel& value) {
    bool enabled=false;
    if(component != kHoldState || property != kFullscreenProperty || !value.readBool(enabled)) abort();
    fullscreen.push_back(enabled);
}
bool PluginApp::start() { abort(); }
Parcel::Parcel(bool value) { storage_[0]=value ? 1 : 0; }
bool Parcel::readBool(bool& value) const { value = storage_[0]!=0; return true; }
TextID::TextID(unsigned) {}
}

static void require(bool condition, const char* message)
{
    if (!condition) {
        fprintf(stderr, "iDrive handoff: %s\n", message);
        exit(1);
    }
}
static void write_file(const char* path, const char* text)
{
    int fd = test_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    require(fd >= 0, "create fixture");
    const size_t size = strlen(text);
    require(write(fd, text, size) == (ssize_t)size, "write fixture");
    close(fd);
}
static bool exists(const char* path) { return test_access(path, F_OK) == 0; }
static void request_exit(long long deadline)
{
    char text[40];
    snprintf(text, sizeof(text), "%lld\n", deadline);
    write_file(kExitToIdrive, text);
}

static void test_parking(bmw::PluginApp& app)
{
    Entry e;
    e.app = &app;
    e.target.app = &app;
    bmw::Parcel parcel(false);

    test_unlink(kLeave);
    test_unlink(kHidden);
    e.focusMask = 1;
    Entry::holdFocus(&e.slots[0], parcel);
    e.checker.run();
    require(exists(kHidden), "hide after focus loss");
    pdcStateChanged(1);
    require(g_pdcActive && g_pdcFromAa, "recognize parking after recent focus loss");
    const size_t count = events.size();
    e.hold("test parking");
    require(events.size() == count, "do not request projection while parking");
    write_file(kShowRequest, "");
    write_file(kLeave, "");
    e.target.run();
    require(!exists(kShowRequest) && exists(kLeave) && events.size() == count,
            "ignore show while parking without consuming driver navigation");
    pdcStateChanged(2);
    require(!exists(kPdcReturn), "do not return after driver navigation during parking");

    test_unlink(kLeave);
    test_unlink(kHidden);
    e.focusMask = 1;
    pdcStateChanged(1);
    require(g_pdcFromAa && exists(kHidden), "hide when parking interrupts projection");
    pdcStateChanged(2);
    require(exists(kPdcReturn), "queue parking return");
    write_file(kLeave, "");
    e.focusMask = 0;
    e.target.run();
    require(!exists(kPdcReturn) && exists(kLeave) && events.size() == count,
            "cancel queued parking return if driver navigated before polling");

    test_unlink(kLeave);
    test_unlink(kHidden);
    e.focusMask = 1;
    pdcStateChanged(1);
    pdcStateChanged(2);
    e.target.run();
    require(!exists(kHidden) && !exists(kPdcReturn) && events.size() == count,
            "restore visibility without requesting focus if parking left hold focused");

    test_unlink(kLeave);
    write_file(kHidden, "");
    e.focusMask = 0;
    g_projectionLostMs = now_ms() - 1500;
    pdcStateChanged(1);
    require(!g_pdcFromAa, "do not return after an old focus loss");
    pdcStateChanged(2);
    require(!exists(kPdcReturn), "old focus loss does not queue a return");

    test_unlink(kHidden);
    e.focusMask = 1;
    pdcStateChanged(1);
    pdcStateChanged(2);
    e.focusMask = 0;
    e.lastHoldMs = now_ms();
    e.target.run();
    require(exists(kPdcMenu) && e.target.pdcStep == 1 && events.size() == count,
            "request MENU before attempting parking return");
    char ack[40];
    snprintf(ack, sizeof(ack), "%lld\n", e.target.pdcToken);
    write_file(kPdcMenuAck, ack);
    e.target.run();
    require(e.target.pdcStep == 2 && events.size() == count, "wait after acknowledged MENU");
    e.target.pdcAtMs = now_ms() - 1;
    e.target.run();
    require(e.target.pdcStep == 2 && events.size() == count, "defer parking return during focus rate limit");
    e.lastHoldMs = now_ms() - 1100;
    e.target.pdcAtMs = now_ms() - 1;
    e.target.run();
    require(e.target.pdcStep == 0 && events.size() == count + 1,
            "return after MENU when no driver exit intervened");

    test_unlink(kLeave);
    test_unlink(kHidden);
    e.focusMask = 1;
    pdcStateChanged(1);
    pdcStateChanged(2);
    e.focusMask = 0;
    e.target.run();
    require(e.target.pdcStep == 1, "start second parking return");
    write_file(kLeave, "");
    e.target.run();
    require(e.target.pdcStep == 0 && !exists(kPdcMenu), "driver navigation cancels pending MENU");
}

static void test_connection_controls(bmw::PluginApp& app)
{
    Entry e;
    e.app = &app;
    e.back.app = &app;
    bmw::Parcel parcel(true);
    test_unlink(kGateOn);
    test_unlink(kRequest);
    g_entrySeen = false;
    Entry::connectFocus(&e, parcel);
    require(!exists(kRequest), "restored connect page cannot request a connection");
    g_entrySeen = true;
    write_file(kState, "state=running phone=1\n");
    e.entrySinceMs = now_ms();
    Entry::connectFocus(&e, parcel);
    Entry::bootFocus(&e, parcel);
    require(!exists(kRequest) && !exists(kGateOn), "transient entry cannot connect or change settings");
    write_file(kState, "state=waiting_for_phone phone=0\n");
    Entry::bootFocus(&e, parcel);
    require(exists(kGateOn), "turn automatic connection off");
    Entry::connectFocus(&e, parcel);
    require(exists(kRequest), "explicit connect creates a request");
    test_unlink(kRequest);
    e.lastBootToggleMs -= 2100;
    Entry::bootFocus(&e, parcel);
    require(!exists(kGateOn), "turn automatic connection on");
}

static void test_terminal_focus(bmw::PluginApp& app)
{
    Entry e;
    e.app=&app;
    e.target.app=&app;
    write_file(kState, "state=running phone=1\n");
    test_unlink(kLeave);
    test_unlink(kHidden);
    test_unlink(kTuiKey);
    test_unlink(kRekey);
    const size_t count=events.size();
    e.hold("first show",false);
    require(events.size()==count+1 && events.back()==kEvOpenApp && e.openPending,
            "open app using combined action before first focus");
    bmw::Parcel yes(true);
    Entry::entryFocus(&e,yes);
    require(e.opened && !e.openPending, "entry focus opens app");
    Entry::holdFocus(&e.slots[0],yes);
    require(!fullscreen.empty() && fullscreen.back(), "enable fullscreen on projection focus");
    write_file(kTuiKey, "");
    e.keyWatch.run();
    require(!fullscreen.back() && exists(kRekey) && !exists(kTuiKey),
            "release fullscreen before acknowledging key handoff");
    test_unlink(kRekey);
    Entry::settingsFocus(&e,yes);
    require(e.settingsFocused && e.back.settings && exists(kHidden) && exists(kLeave),
            "opening settings hides projection and cancels automatic return");
    test_unlink(kPromptsOff);
    e.entrySinceMs=now_ms();
    Entry::promptsFocus(&e,yes);
    require(!exists(kPromptsOff), "transient entry cannot change prompt setting");
    e.entrySinceMs-=1100;
    Entry::promptsFocus(&e,yes);
    require(exists(kPromptsOff), "disable other-source prompts");
    e.lastPromptsToggleMs-=2100;
    Entry::promptsFocus(&e,yes);
    require(!exists(kPromptsOff), "enable other-source prompts");
    const size_t before_settings=events.size();
    e.back.app=&app;
    e.back.run();
    require(events.size()==before_settings+1 && events.back()==750,
            "setting action returns to settings rather than the entry page");
    bmw::Parcel no(false);
    Entry::settingsFocus(&e,no);
    Entry::holdFocus(&e.slots[0],yes);
    require(!e.settingsFocused && !e.back.settings && !exists(kHidden) && !exists(kLeave),
            "returning to projection restores its visibility");
}

int main(int argc, char** argv)
{
    require(argc == 2, "expected private fixture directory");
    test_dir = argv[1];
    write_file(kState, "state=running phone=1\n");
    bmw::IDispatcher dispatcher;
    bmw::Bundle bundle;
    bmw::PluginApp app(dispatcher, bmw::BasicString<char>("test"), bundle, bundle);
    Entry e;
    e.app = &app;
    e.target.app = &app;
    e.entrySinceMs = now_ms();
    require(e.transientEntryAction(), "block button action on a transient live-session entry page");
    e.entrySinceMs -= 1100;
    require(!e.transientEntryAction(), "allow intentional action once the entry page settles");
    e.entrySinceMs = now_ms();
    write_file(kState, "state=waiting_for_phone phone=0\n");
    require(!e.transientEntryAction(), "do not block an idle entry page");
    write_file(kState, "state=running phone=1\n");
    e.focusMask = 1;
    e.showUntilMs = now_ms() + 4000;
    e.showRetryAtMs = now_ms() + 1000;
    g_pdcFromAa = true;
    write_file(kShowRequest, "");
    request_exit(now_ms() - 1);
    e.target.run();
    require(events.empty() && !e.exitPending, "ignore stale exit request");
    request_exit(now_ms() + 4000);
    e.target.run();
    require(events.size() == 1 && events[0] == 720 && e.exitPending, "request main menu");
    require(!exists(kShowRequest) && exists(kLeave) && !g_pdcFromAa &&
            !e.showUntilMs && !e.showRetryAtMs, "cancel stale return requests");
    e.exitRetryMs = now_ms() - 1;
    e.target.run();
    require(events.size() == 2 && events[1] == 721, "retry with a different event");
    e.focusMask = 0;
    e.checker.run();
    require(!e.exitPending && exists(kHidden) && !exists(kLeave), "hide only after HMI focus leaves");

    test_unlink(kHidden);
    e.focusMask = 1;
    request_exit(now_ms() + 4000);
    e.target.run();
    require(e.exitPending && events.back() == 722, "a second exit uses the next event");
    e.exitDeadlineMs = now_ms() - 1;
    e.target.run();
    require(!e.exitPending && !exists(kLeave) && !exists(kHidden) && fullscreen.back(),
            "failed handoff restores fullscreen and does not hide iDrive");

    request_exit(now_ms() + 4000);
    e.target.run();
    write_file(kShowRequest, "");
    e.target.run();
    require(!e.exitPending && !exists(kLeave), "explicit show cancels pending exit");
    test_unlink(kLeave);
    test_unlink(kShowRequest);
    test_parking(app);
    test_connection_controls(app);
    test_terminal_focus(app);
    puts("iDrive exit handoff OK");
    return 0;
}
