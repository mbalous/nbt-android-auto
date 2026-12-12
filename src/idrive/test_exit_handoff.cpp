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
static unsigned spawn_count;
static std::string spawn_command;
static pid_t spawn(const char*, int, const int*, const struct inheritance*, char* const argv[], char* const[])
{
    ++spawn_count;
    if (argv[1] && !strcmp(argv[1], "-c") && argv[2])
        spawn_command = argv[2];
    return 123;
}
static std::string test_dir;
static bool fail_marker_sync, fail_marker_unlink, fail_boot_unlink;
static std::string test_path(const char* path)
{
    const char prefix[] = "/fs/ram3/";
    const char package[] = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/";
    if (strncmp(path, prefix, sizeof(prefix)-1) == 0) return test_dir + "/" + (path + sizeof(prefix)-1);
    if (strncmp(path, package, sizeof(package)-1) == 0) return test_dir + "/" + (path + sizeof(package)-1);
    return path;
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
static int test_fsync(int fd)
{
    if (fail_marker_sync) { errno = EIO; return -1; }
    return fsync(fd);
}
static int test_unlink(const char* path)
{
    if ((fail_marker_unlink && test_path(path) == test_dir + "/plugin-init.pending") ||
        (fail_boot_unlink && test_path(path) == test_dir + "/start-at-boot.off")) {
        errno = EACCES;
        return -1;
    }
    return unlink(test_path(path).c_str());
}
static int test_access(const char* path, int mode) { return access(test_path(path).c_str(), mode); }
static int test_stat(const char* path, struct stat* st) { return stat(test_path(path).c_str(), st); }
#define open test_open
#define fsync test_fsync
#define unlink test_unlink
#define access test_access
#define stat(path, st) test_stat(path, st)
#include "../../toolchain/framework-api/include/bmw/hmi.hpp"
#include "aa_entry_plugin.cpp"
#undef open
#undef fsync
#undef unlink
#undef access
#undef stat

static std::vector<unsigned> events;
static unsigned posts;
static unsigned constructions;
static std::vector<std::string> subscriptions, removals;
static unsigned stops, stopped_after_removals;
static bool parcel_focus;
static std::vector<bool> boot_model_values;
static unsigned registered_action;
static bmw::ActionDelegate registered_delegate;
namespace bmw {
template<class T> BasicString<T>::BasicString(const T* data) : data_(const_cast<T*>(data)) {}
template<class T> BasicString<T>::BasicString(const BasicString& other) : data_(other.data_) {}
template<class T> BasicString<T>::~BasicString() {}
class IDispatcher {};
class Bundle {};
PluginApp::PluginApp(IDispatcher&, BasicString<char>, const Bundle&, const Bundle&) { ++constructions; }
PluginApp::~PluginApp() {}
void PluginApp::post(Runnable*, unsigned) { ++posts; }
void PluginApp::triggerEvent(unsigned event) { events.push_back(event); }
void PluginApp::updateModel(unsigned, int) {}
void PluginApp::updateModel(unsigned, const TextID&) {}
void PluginApp::updateModel(unsigned id, bool value) { if(id==kBootModel)boot_model_values.push_back(value); }
void PluginApp::cdsAddPropertyChangedEventHandler(BasicString<char>& key, unsigned, const CdsDelegate&)
{
    subscriptions.push_back(*reinterpret_cast<char* const*>(&key));
}
void PluginApp::cdsRemovePropertyChangedEventHandler(BasicString<char>& key)
{
    removals.push_back(*reinterpret_cast<char* const*>(&key));
}
void PluginApp::stop() { ++stops; stopped_after_removals = removals.size(); }
void PluginApp::addHandler(unsigned id, const ActionDelegate& handler)
{
    registered_action=id;
    registered_delegate=handler;
}
void PluginApp::addHandler(unsigned, unsigned, const ActionDelegate&) {}
bool Parcel::readBool(bool& value) const { value = parcel_focus; return true; }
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

int main(int argc, char** argv)
{
    require(argc == 2, "expected private fixture directory");
    test_dir = argv[1];
    bool running = false;
    write_file(kState, "state=connecting\nphone=1\nsetup=usb\n");
    require(readStatus(&running) == kTxtUsbSetup && !running, "show USB setup");
    write_file(kState, "state=connecting\nphone=1\nsetup=version\n");
    require(readStatus(&running) == kTxtVersion && !running, "show version exchange");
    write_file(kState, "state=connecting\nphone=1\nsetup=tls\n");
    require(readStatus(&running) == kTxtTls && !running, "show TLS exchange");
    write_file(kState, "state=connecting\nphone=1\nsetup=discovery\n");
    require(readStatus(&running) == kTxtDiscovery && !running, "show service discovery");
    write_file(kState, "state=connecting\nphone=1\nsetup=usb\n");
    require(readStatus(&running) == kTxtUsbSetup && !running, "show USB again on retry");
    write_file(kState, "state=running\nphone=1\nsetup=video_unconfirmed\n");
    require(readStatus(&running) == kTxtVideoUnconfirmed && running, "handshake is not picture readiness");
    write_file(kState, "state=unsupported_device\nphone=1\nsetup=discovery\n");
    require(readStatus(&running) == kTxtUnsupported && !running, "terminal status wins over stale setup");
    write_file(kState, "state=clock_invalid\nphone=1\nsetup=tls\n");
    require(readStatus(&running) == kTxtClockInvalid && !running, "show the clock error instead of TLS progress");
    write_file(kState, "state=running phone=1\n");
    require(readStatus(&running) == kTxtRunning && running, "older supervisor keeps its connected status");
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
    write_file(kBackKey, "");
    request_exit(now_ms() - 1);
    e.target.run();
    require(events.empty() && !e.exitPending, "ignore stale exit request");
    request_exit(now_ms() + 4000);
    e.target.run();
    require(events.size() == 1 && events[0] == 720 && e.exitPending, "request main menu");
    require(!exists(kShowRequest) && !exists(kBackKey) && exists(kLeave) && !g_pdcFromAa &&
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
    require(!e.exitPending && !exists(kLeave) && !exists(kHidden), "failed handoff does not hide iDrive");

    request_exit(now_ms() + 4000);
    e.target.run();
    write_file(kShowRequest, "");
    e.target.run();
    require(!e.exitPending && !exists(kLeave), "explicit show cancels pending exit");

    Entry after_back;
    after_back.app = &app;
    write_file(kBackKey, "");
    const size_t before_back = events.size();
    after_back.checker.run();
    require(events.size() == before_back + 1 && events.back() == kEvPoolFirst &&
            !exists(kBackKey) && !exists(kHidden), "recover projection focus after physical BACK");

    Entry settings;
    settings.app = settings.target.app = &app;
    settings.showUntilMs = now_ms() + 4000;
    settings.showRetryAtMs = now_ms() + 1000;
    write_file(kShowRequest, "");
    bmw::Parcel focus;
    parcel_focus = true;
    const size_t before_settings = events.size();
    Entry::entryFocus(&settings, focus);
    require(settings.entryFocused && settings.target.target == kHoldState && exists(kRequest) &&
            exists(kHidden) && !exists(kShowRequest) && !settings.showUntilMs && !settings.showRetryAtMs,
            "opening settings with a live session hides projection and cancels queued reopens");
    settings.visibleMask = 1;
    settings.checker.run();
    settings.run();
    require(events.size() == before_settings, "settings do not redirect to projection on a focus check or status poll");
    require(boot_model_values.size() == 1 && boot_model_values.back(), "missing flag initializes checkbox as checked");
    const unsigned before_toggle = posts;
    require(Entry::bootToggle(&settings, focus) && exists(kBootOff) && !boot_model_values.back(),
            "unchecking persists the preference and updates the boolean model");
    fail_boot_unlink = true;
    require(!Entry::bootToggle(&settings, focus) && exists(kBootOff) && !boot_model_values.back(),
            "a failed save restores the checkbox to the persisted value");
    fail_boot_unlink = false;
    require(Entry::bootToggle(&settings, focus) && !exists(kBootOff) && boot_model_values.back(),
            "checking removes the flag and updates the boolean model");
    require(settings.entryFocused && posts == before_toggle && events.size() == before_settings,
            "changing the checkbox does not navigate away");
    parcel_focus = false;
    Entry::entryFocus(&settings, focus);
    require(!Entry::bootToggle(&settings, focus) && !exists(kBootOff), "ignore checkbox actions outside settings");
    parcel_focus = true;
    sysAskFocus(&settings, focus);
    write_file(kShowRequest, "");
    settings.target.run();
    require(events.size() == before_settings && exists(kHidden) && !exists(kShowRequest),
            "a show request cannot interrupt a settings subpage");
    parcel_focus = false;
    sysAskFocus(&settings, focus);
    parcel_focus = true;
    Entry::holdFocus(&settings.slots[0], focus);
    require(!settings.settingsFocused() && !exists(kHidden), "selecting the projection state restores the picture");
    g_cds.scheduled = false;

    test_unlink(kState);
    write_file(kBoot, "");
    constructions = posts = spawn_count = 0;
    write_file(kFactoryPending, "");
    require(!create(dispatcher, "test", bundle, bundle) &&
            !create(dispatcher, "test", bundle, bundle) && !constructions &&
            !posts && !spawn_count && exists(kFactoryPending),
            "quarantine skips factory work and persists across attempts");
    require(test_unlink(kFactoryPending) == 0, "clear quarantine manually");
    fail_marker_sync = true;
    require(!create(dispatcher, "test", bundle, bundle) && !constructions && exists(kFactoryPending),
            "a sync failure refuses initialization and keeps the marker");
    fail_marker_sync = false;
    require(test_unlink(kFactoryPending) == 0, "clear failed guard marker");
    bmw::IPluginApp* plugin = create(dispatcher, "test", bundle, bundle);
    require(plugin && constructions == 1 && !exists(kFactoryPending) && posts == 0 && spawn_count == 0 &&
            registered_action == kBootAction && registered_delegate.object == &entry && registered_delegate.stub,
            "successful factory clears the marker without starting background work");
    parcel_focus = false;
    Entry::entryFocus(&entry, focus);
    Entry::holdFocus(&entry.slots[0], focus);
    require(posts == 0 && spawn_count == 0, "initial unfocused events do not start background work");
    parcel_focus = true;
    Entry::entryFocus(&entry, focus);
    require(spawn_count == 1 && g_cds.scheduled, "opening the page starts the service and subscriptions");
    require(registered_delegate.stub(registered_delegate.object, focus) && exists(kBootOff) &&
            !boot_model_values.back(), "the registered checkbox delegate handles the live entry's action");
    require(test_unlink(kBootOff) == 0, "restore the default setting for the next factory");
    const unsigned after_open = posts;
    Entry::entryFocus(&entry, focus);
    require(spawn_count == 1 && posts == after_open, "repeated focus does not duplicate launch or subscriptions");
    g_lastRestart = 0;
    restartService();
    require(spawn_count == 2 && spawn_command.find("sh /var/opt/hmi/data/rw/NbtAndroidAutoRT/boot.sh") !=
            std::string::npos, "fallback restart command is not truncated");
    FILE* shell = popen("sh -n", "w");
    require(shell && fputs(spawn_command.c_str(), shell) >= 0 && pclose(shell) == 0,
            "fallback restart command has valid shell syntax");
    g_cds.run();
    g_cds.run();
    require(subscriptions.size() == 3, "CDS callback registers only once");
    const unsigned before_destroy = posts;
    destroy(plugin);
    destroy(plugin);
    g_cds.run();
    entry.target.run();
    require(stops == 1 && removals == subscriptions && stopped_after_removals == 3 &&
            posts == before_destroy && subscriptions.size() == 3,
            "unsubscribe exactly the registered keys before stop and skip queued work after destroy");
    fail_marker_unlink = true;
    plugin = create(dispatcher, "test", bundle, bundle);
    require(plugin && !entry.entryFocused && !g_entrySeen && exists(kFactoryPending),
            "a clear failure retains the initialized plugin and the marker");
    destroy(plugin);
    require(stops == 2 && removals.size() == 3, "stop even when CDS registration was never scheduled");
    fail_marker_unlink = false;
    require(!create(dispatcher, "test", bundle, bundle) && constructions == 2 && exists(kFactoryPending),
            "teardown does not clear quarantine");
    require(test_unlink(kFactoryPending) == 0, "clear quarantine before queued-registration test");
    plugin = create(dispatcher, "test", bundle, bundle);
    require(plugin != NULL, "recreate for queued CDS registration");
    g_cds.start();
    require(g_cds.scheduled && !g_cds.subscribed, "CDS registration is queued");
    destroy(plugin);
    g_cds.run();
    require(stops == 3 && removals.size() == 3 && subscriptions.size() == 3,
            "destroy skips removal for queued registration and the stale callback cannot subscribe");
    puts("iDrive exit handoff OK");
    return 0;
}
