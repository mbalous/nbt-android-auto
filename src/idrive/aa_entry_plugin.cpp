// libNbtAndroidAuto.so - the "Android Auto" entry under Multimedia (HMI plugin, in the installed package).
//
// The picture is not drawn by this page: nbt_hwvideo shows the hardware video window in front of the HMI (the very
// first version used a WAL sprite, see experiments/wal-overlay; some comments below still say so). This page
//   - "Connect" requests a connection when automatic connection is disabled ($P/gate-on)
//   - shows the connection status (from /fs/ram3/nbt-aa-state, written by native_service at least every 2 s):
//       no phone / phone found, starting / replug needed / device without Android Auto / several devices / service down
//   - brings Android Auto to the front as soon as it runs: iDrive is moved to the inert hold state 13 (focusEvent 52),
//     where controller turns / pushes / tilts do nothing in iDrive (nbt_knob forwards them to the phone), and the overlay
//     is shown (/fs/ram3/nbt-aa-hidden removed). Same idea as the NBT-AAD reference rhmiapp state 13 and iDrive's own
//     ST_CarPlay state.
//   - while Android Auto runs, the menu entry itself leads straight to the deepest hold state (2026-11-12): its action
//     takes the target from model 5 (raIntModel), which a poller sets to 20 or 10. Car 2026-11-12: after a while iDrive
//     ignored every focus event 52/54 (the entry page lost the focus, no hold state got it, until a reboot), so opening
//     the entry no longer depends on them. The poller starts with the first focus event of one of our pages (posts from
//     create() did not run on this HMI); until then the entry page and its focus event do the job as before.
//   - fullscreen TerminalUI owns controller input. A short BACK goes to the phone; MENU and long BACK are handed to iDrive.
//   - MENU / MEDIA / NAV / COM / MAP / OPTION leave the page the iDrive way: the overlay hides, the session keeps running
//     in the background. Multimedia -> Android Auto then brings the running session to the front at once.
//   - "Connect automatically: on/off" (inert page 35): switches the persistent gate-on flag.
//   - "Restart system" (page 33 asks, its button leads to the inert page 34): reboots the head unit with nbt_reset
//     (UDS 11 01 through the gateway), formerly the separate NbtReboot plugin ("Restart iDrive" under Multimedia).
// Automatic hold events are limited to 10 per minute.
// ABI as in experiments/png-pipeline/dynamic_image_plugin.cpp (vehicle-tested PluginApp ctor, addHandler(state,1,...) focus events, post()).
// Checked in this car's libraries: PluginApp::triggerEvent(unsigned), updateModel(unsigned, TextID const&),
// TextID(unsigned) = ID(id, 0x28) (libCoreFramework.A.so); focusEvent/parentId are known to this HmiMain3D.
#include "nbt_image_abi.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#ifdef NBT_OPEN_TOOLCHAIN
#include "qnx_spawn_compat.h"   // the open sysroot has no <spawn.h>
#else
#include <spawn.h>
#endif
#include <signal.h>
#include <pthread.h>
#include <new>
extern char** environ;
namespace bmw {
class IDispatcher; class Bundle; class IPluginApp;
class Parcel { public: explicit Parcel(bool); bool readBool(bool&) const; private: uint32_t storage_[5]; };
template<class R,class A1,class A2,class A3,class A4> struct Delegate {
    void* object;
    R (*stub)(void*,A1);
};
typedef Delegate<bool,const Parcel&,void,void,void> ActionDelegate;
typedef Delegate<bool,const BasicString<unsigned short>&,void,void,void> CdsDelegate;
class TextID {
public:
    explicit TextID(unsigned id);   // _ZN3bmw6TextIDC1Ej -> ID(id, 0x28): {u32 id, u32 type}, trivially destructible
private:
    uint32_t storage_[4];           // 8 bytes used, extra room is harmless
};
class PluginApp {
public:
    PluginApp(IDispatcher&,BasicString<char>,const Bundle&,const Bundle&);
    ~PluginApp();
    void post(Runnable*,unsigned);
    void triggerEvent(unsigned);
    void updateModel(unsigned,const TextID&);
    void updateModel(unsigned,int);   // _ZN3bmw9PluginApp11updateModelEji (in this car's libAppFramework.A.so)
    void addHandler(unsigned,unsigned,const ActionDelegate&);
    void addHandler(unsigned,const ActionDelegate&);
    void setProperty(unsigned,unsigned,const Parcel&);
    // this car's libAppFramework.A.so (2026-11-17): start() = state 0/4 -> 1 + PluginAppHandler::start() (the queue of
    // post()ed runnables is served from then on); the HMI calls it only when the page is first opened.
    bool start();
    void cdsAddPropertyChangedEventHandler(BasicString<char>&,unsigned,const CdsDelegate&);
private:
    uint32_t opaque_[1024];
};
}
namespace {
const char* const kRequest="/fs/ram3/nbt-aa-request";
const char* const kHidden="/fs/ram3/nbt-aa-hidden";
const char* const kState="/fs/ram3/nbt-aa-state";
const char* const kLeave="/fs/ram3/nbt-aa-leave";
const char* const kExitToIdrive="/fs/ram3/nbt-aa-exit-to-idrive";
const char* const kTuiKey="/fs/ram3/nbt-aa-tuikey";
const char* const kRekey="/fs/ram3/nbt-aa-rekey";
const unsigned kEvOpenApp=740, kOpenAppAction=742, kTuiAction=744, kFullscreenProperty=13;
const unsigned kEntryState=10, kHoldState=13, kFocus=1, kStatusModel=4;
// picture mode selection (2026-11-08): buttons on page 10 lead to the inert states 30 (16:9) / 31 (widescreen); their
// focus handler stores the mode, restarts the service and sends focus event 53 back to page 10
const unsigned kMode169State=30, kModeWideState=31, kEvEntry=53, kModel169=6, kModelWide=7;
const unsigned kRestartState=32;                     // "Android Auto neu starten" -> inert page 32, back to 10
const unsigned kSettingsState=40, kPromptsState=42, kPromptsModel=765;
const unsigned kBootState=35, kBootModel=91;
const unsigned kConnectState=36;
const char* const kGateOn="/var/opt/hmi/data/rw/NbtAndroidAutoRT/gate-on";
const char* const kPromptsOff="/var/opt/hmi/data/rw/NbtAndroidAutoRT/prompts-off";
bool bootOn() { return access(kGateOn,F_OK)!=0; }
// The real reason iDrive "ignored" 52 / 54 (car 2026-11-18, HmiMain3D CFocusEvent::perform @0x88fd70b): every focus
// event object counts its performs and refuses from the 12th on ("FocusEvent counter > 10"; never reset, only apps with
// the RHMI permission rhmi.unlimitedfocusevents are exempt). So the XML has a pool of 500 focus events (200..699, all
// to hold state 13); hold() uses each 10 times, then the next, and moves on at once after an ignored one.
const unsigned kEvPoolFirst=200, kEvPoolCount=500, kEvPoolUses=10;   // 500 (user 2026-11-18: long drives), was 100
// text ids in NbtAndroidAuto_ALL_Texts.zip (make_aa_entry_resources.py)
enum { kTxtConnectUsb=2, kTxtNoPhone=3, kTxtStarting=4, kTxtRunning=5, kTxtReplug=6, kTxtUnsupported=7,
       kTxtServiceDown=8, kTxtSeveral=9, kTxt169=11, kTxtWide=12, kTxt169On=16, kTxtWideOn=17,
       kTxtBootOn=31, kTxtBootOff=32, kTxtPromptsOn=37, kTxtPromptsOff=38 };
void touch(const char* path) { int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0644); if(fd>=0)close(fd); }
// --- automatic start of the Android Auto service (boot.sh of the persistent package), like the NBT-AAD reference:
// QNX spawn() into a new process group, no zombie, stdin/out/err /dev/null. Rate-limited to one start per 30 s.
const char* const kBoot="/var/opt/hmi/data/rw/NbtAndroidAutoRT/boot.sh";
long g_lastLaunch=0;
long mono_s() { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (long)t.tv_sec; }
void launchService() {
    long t=mono_s();
    if(g_lastLaunch&&t-g_lastLaunch<30)return;
    g_lastLaunch=t;
    if(access(kBoot,R_OK)!=0)return;
    int nul=open("/dev/null",O_RDWR);
    if(nul<0)return;
    int fdmap[3]={nul,nul,nul};
    struct inheritance inh;
    memset(&inh,0,sizeof(inh));
    inh.flags=SPAWN_SETGROUP|SPAWN_SETSIGDEF|SPAWN_SETSIGMASK|SPAWN_NOZOMBIE;
    inh.pgroup=SPAWN_NEWPGROUP;
    sigfillset(&inh.sigdefault);
    sigemptyset(&inh.sigmask);
    char* argv[]={(char*)"/bin/sh",(char*)kBoot,0};
    char* envp[]={(char*)"PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin",0};
    spawn("/bin/sh",3,fdmap,&inh,argv,envp);
    close(nul);
}
// --- picture mode: flag file in the persistent package (read by boot.sh). split800 = "16:9" (1:1 at the left, iDrive
// split screen on the right), anamorph = "widescreen" (default when no flag exists). The service is restarted so the
// new mode applies; the phone negotiates its video format at the next connection.
const char* const kPkg="/var/opt/hmi/data/rw/NbtAndroidAutoRT";
bool modeIs169() { return access("/var/opt/hmi/data/rw/NbtAndroidAutoRT/split800",F_OK)==0; }
long g_lastMode=0;
// set when page 10 got the focus in this boot: the mode / restart buttons sit on it, so a real press always comes after
// it, while a mode page the HMI restores at boot does not (replaces the former "nothing in the first 60 s" guard)
bool g_entrySeen=false;
void plog(const char* what,int a);
// restart of the Android Auto service (not the head unit): stop native_service, wait for its lock to go, run boot.sh.
// flag = new picture mode flag file, or 0 to keep the mode (restart button, user request 2026-11-08: recovery when
// Android Auto shows "connected" but the picture does not come)
void restartService(const char* flag) {
    long t=mono_s();
    if(!g_entrySeen){plog("restart ignored: page 10 not opened in this boot (restored state)",0);return;}
    if(g_lastMode&&t-g_lastMode<10){plog("restart ignored: less than 10 s after the last one",0);return;}
    g_lastMode=t;
    int nul=open("/dev/null",O_RDWR);
    if(nul<0)return;
    int fdmap[3]={nul,nul,nul};
    struct inheritance inh;
    memset(&inh,0,sizeof(inh));
    inh.flags=SPAWN_SETGROUP|SPAWN_SETSIGDEF|SPAWN_SETSIGMASK|SPAWN_NOZOMBIE;
    inh.pgroup=SPAWN_NEWPGROUP;
    sigfillset(&inh.sigdefault);
    sigemptyset(&inh.sigmask);
    char cmd[512];
    char modeCmd[96]="";
    if(flag)snprintf(modeCmd,sizeof(modeCmd),"rm -f anamorph center800 split800 classic; touch %s; ",flag);
    snprintf(cmd,sizeof(cmd),"cd %s || exit 1; %s"
             "slay -f -Q -s TERM native_service; i=0; while test -e /fs/ram3/nbt-aa-native/service.lock -a $i -lt 20; "
             "do sleep 1; i=$((i+1)); done; slay -f -Q -s KILL native_service; rm -f /fs/ram3/nbt-aa-native/service.lock; "
             "sh %s",kPkg,modeCmd,kBoot);
    char* argv[]={(char*)"/bin/sh",(char*)"-c",cmd,0};
    // restart.sh of the package (2026-11-09) does the same after a diagnostic snapshot; the inline command is the fallback
    const char* const script="/var/opt/hmi/data/rw/NbtAndroidAutoRT/restart.sh";
    char* argvScript[]={(char*)"/bin/sh",(char*)script,(char*)(flag?flag:""),0};
    char* envp[]={(char*)"PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin",0};
    spawn("/bin/sh",3,fdmap,&inh,access(script,R_OK)==0?argvScript:argv,envp);
    close(nul);
}
void setMode(bool split) { restartService(split?"split800":"anamorph"); }
// started once from create(): factory-time posts did not run on this HMI (2026-11-06), so a detached thread waits
// no delay (user 2026-11-12): boot.sh is started as soon as the HMI has created the plugin
void* autostartThread(void*) { launchService(); return 0; }
long now_s() { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (long)t.tv_sec; }
long long now_ms() { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (long long)t.tv_sec*1000+t.tv_nsec/1000000; }
// small diagnostic log (car 2026-11-07: after a while MENU no longer left Android Auto); bounded to 64 KB
void plog(const char* what,int a=0) {
    const char* const path="/fs/ram3/nbt-aa-plugin.log";
    struct stat st;
    int flags=O_WRONLY|O_CREAT|O_APPEND;
    if(stat(path,&st)==0&&st.st_size>65536)flags=O_WRONLY|O_CREAT|O_TRUNC;
    int fd=open(path,flags,0644);
    if(fd<0)return;
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    char line[96]; int n=snprintf(line,sizeof(line),"%ld.%03ld %s %d\n",(long)t.tv_sec,t.tv_nsec/1000000,what,a);
    if(n>0)write(fd,line,(size_t)n);
    close(fd);
}
// reads native_service's public status; returns the text to show, *running = Android Auto session active
unsigned readStatus(bool* running) {
    *running=false;
    struct stat st;
    if(stat(kState,&st)!=0||time(0)-st.st_mtime>8) return kTxtServiceDown;   // rewritten every 2 s while alive
    char buf[160]; int fd=open(kState,O_RDONLY); if(fd<0) return kTxtServiceDown;
    ssize_t n=read(fd,buf,sizeof(buf)-1); close(fd); if(n<=0) return kTxtServiceDown; buf[n]=0;
    const bool phone=strstr(buf,"phone=1")!=0;
    if(strstr(buf,"state=running")){*running=true;return kTxtRunning;}
    if(strstr(buf,"state=connecting")||strstr(buf,"state=starting_decoder")||strstr(buf,"state=draining")) return kTxtStarting;
    if(strstr(buf,"state=replug_required")) return kTxtReplug;
    if(strstr(buf,"state=unsupported_device")) return kTxtUnsupported;
    if(strstr(buf,"state=several_devices")) return kTxtSeveral;
    if(strstr(buf,"state=waiting_for_hmi")) return phone?kTxtStarting:kTxtNoPhone;   // request just written
    if(strstr(buf,"state=waiting_for_phone")) return kTxtNoPhone;
    return kTxtConnectUsb;
}
class Entry;
const unsigned kHoldCount=1;
class Checker : public bmw::Runnable {
public:
    Entry* e; bool pending;
    Checker():e(0),pending(false) {}
    void run();
};
class KeyWatch : public bmw::Runnable {
public:
    Entry* e; bool pending;
    KeyWatch():e(0),pending(false) {}
    void start();
    void run();
};
// Safety net: 2.5 s after a re-hold attempt a hold state must have the focus; otherwise the picture is hidden, so turns
// and presses never drive an invisible iDrive page underneath.
class Verifier : public bmw::Runnable {
public:
    Entry* e; bool pending;
    Verifier():e(0),pending(false) {}
    void run();
};
struct HoldSlot { Entry* e; unsigned idx; };
// sends focus event 53 (back to page 10) after a mode choice
class BackToEntry : public bmw::Runnable {
public:
    bmw::PluginApp* app; bool settings;
    BackToEntry():app(0),settings(false) {}
    // 53 first, then 700..709 (each focus event works only 11 times per HMI start, see kEvPoolFirst)
    void run() {
        if(!app)return;
        if(settings){
            static unsigned settingsUses=0;
            const unsigned ev=750+(settingsUses++/10)%10;
            plog("setting chosen -> settings page, focus event",(int)ev);app->triggerEvent(ev);
            return;
        }
        static unsigned uses=0;
        const unsigned ev=uses<10?kEvEntry:700+((uses-10)/10)%10;
        ++uses;
        plog("mode chosen -> back to page 10, focus event",(int)ev);app->triggerEvent(ev);
    }
};
// Show request (2026-11-17, to replace favourite 8): a program creates /fs/ram3/nbt-aa-show; the poll below removes it
// and, while Android Auto runs, sends the hold focus event (52/54, through hold(): rate limit and loop guard apply) to
// bring the picture to the front from wherever iDrive is. Open: whether iDrive honours the focus event while another
// application is in front: car 2026-11-17, yes - brought to the front at once. The poll starts 5 s after the plugin is
// created (so it also serves "Start at boot", before the page was ever opened) and again from the focus handlers.
const char* const kShowRequest="/fs/ram3/nbt-aa-show";
const char* const kPdcReturn="/fs/ram3/nbt-aa-pdc-return";
const char* const kPdcMenu="/fs/ram3/nbt-aa-pdc-menu";
const char* const kPdcMenuAck="/fs/ram3/nbt-aa-pdc-menu-ack";
const char* const kPdcMenuTmp="/fs/ram3/nbt-aa-pdc-menu.tmp";
// Early start (2026-11-17): car log of 2026-11-17 - nothing post()ed ran before the page was first opened (the HMI calls
// PluginApp::start() only then), so the show request did nothing at boot. create() now calls start() itself (a later
// start() from the HMI finds state 1 and just returns true; init()/onInit still come from the HMI as before).
// Car data: CDS properties driving.gear and sensors.PDCStatus (names from NBT-AAD's EVO app), subscribed 3 s after
// create; every change goes to the plugin log and to /fs/ram3/nbt-aa-gear / nbt-aa-pdc. Car 2026-11-17: both exist on
// this NBT; '{"PDCStatus":1}' = parking assistant on screen, 2 = off; gear read '{"gear":15}' in P.
// PDC can report after focus was lost. Remember a recent loss as well as an on-screen interruption, and use a separate
// return request so a later driver navigation cancels it rather than being cleared as with an explicit show request.
void cdsText(const bmw::BasicString<unsigned short>& v,char* out,size_t size) {
    const unsigned short* p=*reinterpret_cast<const unsigned short* const*>(&v);   // data_ = the UTF-16 text itself
    size_t n=0;
    while(p&&p[n]&&n<size-1){out[n]=p[n]<0x80?(char)p[n]:'?';++n;}
    out[n]=0;
}
void cdsLog(const char* name,const char* file,const bmw::BasicString<unsigned short>& v) {
    char text[160];cdsText(v,text,sizeof(text));
    char line[200];snprintf(line,sizeof(line),"CDS %s = '%s'",name,text);
    plog(line,0);
    int fd=open(file,O_WRONLY|O_CREAT|O_TRUNC,0644);
    if(fd>=0){size_t l=strlen(text);text[l]='\n';write(fd,text,l+1);close(fd);}
}
bool onGear(void*,const bmw::BasicString<unsigned short>& v){cdsLog("driving.gear","/fs/ram3/nbt-aa-gear",v);return true;}
// Night mode (user 2026-11-17: Waze stayed white at night): the core advertises the NIGHT_MODE sensor but nothing fed it,
// so the phone always got day. NBT-AAD's vehicle.dayNightChangeOver answers '{"error":400}' on this NBT: HmiMain3D's CDS
// table has no day/night property (car 2026-11-17). controls.headlights ('{"headlights":%d}') is used instead and goes
// to /fs/ram3/nbt-aa-headlights, read by the session: headlights on = night.
bool onHeadlights(void*,const bmw::BasicString<unsigned short>& v){cdsLog("controls.headlights","/fs/ram3/nbt-aa-headlights",v);return true;}
bool g_pdcFromAa=false;   // the parking assistant came up over the Android Auto picture
bool g_pdcActive=false;
int g_pdcLastState=-1;
long long g_projectionLostMs=-100000;
void pdcStateChanged(int st) {
    if(st==g_pdcLastState)return;
    g_pdcLastState=st;
    if(st==1){
        unlink(kPdcMenu);unlink(kPdcMenuAck);unlink(kPdcReturn);
        const long long age=now_ms()-g_projectionLostMs;
        const bool recentLoss=age>=0&&age<=1000;
        g_pdcActive=true;
        g_pdcFromAa=access(kLeave,F_OK)!=0&&(access(kHidden,F_OK)!=0||recentLoss);
        touch(kHidden);
        plog("parking assistant on, Android Auto was on screen",g_pdcFromAa?1:0);
    }else if(st==2){
        g_pdcActive=false;
        if(g_pdcFromAa&&access(kLeave,F_OK)!=0){
            touch(kPdcReturn);
            plog("parking assistant off: back to Android Auto",0);
        }
        g_pdcFromAa=false;
        g_projectionLostMs=-100000;
    }
}
bool onPdc(void*,const bmw::BasicString<unsigned short>& v){
    cdsLog("sensors.PDCStatus","/fs/ram3/nbt-aa-pdc",v);
    char text[160];cdsText(v,text,sizeof(text));
    const char* d=text;while(*d&&(*d<'0'||*d>'9'))++d;
    pdcStateChanged(*d?atoi(d):-1);
    return true;
}
class CdsSubscribe : public bmw::Runnable {
public:
    bmw::PluginApp* app;
    CdsSubscribe():app(0) {}
    void run() {
        if(!app)return;
        bmw::BasicString<char> g("driving.gear"),p("sensors.PDCStatus"),d("controls.headlights");
        bmw::CdsDelegate dg={app,&onGear},dp={app,&onPdc},dd={app,&onHeadlights};
        app->cdsAddPropertyChangedEventHandler(g,0,dg);
        app->cdsAddPropertyChangedEventHandler(p,0,dp);
        app->cdsAddPropertyChangedEventHandler(d,0,dd);
        plog("CDS handlers for driving.gear, sensors.PDCStatus and controls.headlights registered",0);
    }
};
CdsSubscribe g_cds;
// HMI thread, every 250 ms once started: the entry's target (model 5) follows the service state; show requests
const unsigned kTargetModel=5;
bool takeExitRequest(long long* deadline) {
    int fd=open(kExitToIdrive,O_RDONLY);
    if(fd<0){if(errno!=ENOENT)plog("exit to iDrive: cannot open request",errno);return false;}
    char buf[40];
    ssize_t n=read(fd,buf,sizeof(buf)-1);
    int readError=errno;
    close(fd);
    if(unlink(kExitToIdrive)!=0){plog("exit to iDrive: cannot remove request",errno);return false;}
    if(n<=0){plog("exit to iDrive: cannot read request",n<0?readError:0);return false;}
    buf[n]=0;
    char extra;
    if(sscanf(buf,"%lld %c",deadline,&extra)!=1||*deadline<=now_ms()+1000){
        plog("exit to iDrive: invalid or expired request",0);
        return false;
    }
    return true;
}
class TargetPoll : public bmw::Runnable {
public:
    bmw::PluginApp* app; Entry* e; bool active; int target, pdcStep;
    long long pdcToken, pdcAtMs;
    TargetPoll():app(0),e(0),active(false),target(10),pdcStep(0),pdcToken(0),pdcAtMs(0) {}
    void start() { if(!active&&app){active=true;app->post(this,0);} }
    void cancelPdc() { pdcStep=0;unlink(kPdcMenu);unlink(kPdcMenuAck); }
    void run();
};
bmw::Parcel* g_fullscreenOn=0;
bmw::Parcel* g_fullscreenOff=0;
class Entry : public bmw::Runnable {
public:
    bmw::PluginApp* app;
    bool stopping, polling, entryFocused, settingsFocused, running, opened, openPending;
    unsigned focusMask;
    unsigned shownText; int shownMode, shownBoot, shownPrompts; long long lastBootToggleMs, lastPromptsToggleMs; long window; unsigned holds, ignoredHolds; long lastAutoHold; long long lastHoldMs, lastFocusMs, entrySinceMs;
    long lastGuardReset;
    Checker checker;
    KeyWatch keyWatch;
    Verifier verifier;
    BackToEntry back;
    TargetPoll target;
    HoldSlot slots[kHoldCount];
    Entry():app(0),stopping(false),polling(false),entryFocused(false),settingsFocused(false),running(false),opened(false),openPending(false),focusMask(0),
            shownText(0),shownMode(0),shownBoot(0),shownPrompts(0),lastBootToggleMs(-100000),lastPromptsToggleMs(-100000),window(0),holds(0),ignoredHolds(0),lastAutoHold(0),lastHoldMs(-100000),lastFocusMs(0),entrySinceMs(-100000),lastGuardReset(-1000),showUntilMs(0),showRetryAtMs(0),evIdx(kEvPoolCount-1),evUses(kEvPoolUses),evIgnoredSeen(0),exitPending(false),exitDeadlineMs(0),exitRetryMs(0),exitUses(0) {
        checker.e=this; keyWatch.e=this; verifier.e=this; target.e=this;
        for(unsigned i=0;i<kHoldCount;++i){slots[i].e=this;slots[i].idx=i;}
    }
    bool holdFocused() const { return focusMask!=0; }
    void fullscreen(bool enabled) {
        if(!g_fullscreenOn)g_fullscreenOn=new bmw::Parcel(true);
        if(!g_fullscreenOff)g_fullscreenOff=new bmw::Parcel(false);
        app->setProperty(kHoldState,kFullscreenProperty,enabled?*g_fullscreenOn:*g_fullscreenOff);
    }
    bool transientEntryAction() const {
        bool sessionRunning=false;
        readStatus(&sessionRunning);
        return sessionRunning&&now_ms()-entrySinceMs<1000;
    }
    void check(unsigned delay) { if(!checker.pending&&!stopping&&app){checker.pending=true;app->post(&checker,delay);} }
    // 5 s (car 2026-11-08: with the focus in the split screen iDrive gave it back only after ~4.4 s; 2.5 s hid the picture
    // in between)
    void verify() { if(!verifier.pending&&!stopping&&app){verifier.pending=true;app->post(&verifier,5000);} }
    // counted=false: a show request and its one follow-up (NAV key, parking assistant, AUX): one per driver action, so
    // they do not use up the loop guard (car 2026-11-18: a few NAV presses -> "refused by loop guard" for a minute)
    void hold(const char* why,bool counted=true) {
        if(exitPending){plog("hold skipped: iDrive handoff pending");return;}
        if(g_pdcActive){plog("hold skipped: parking assistant active");return;}
        // review 2026-11-09: on every entry with Android Auto running the checker (+30 ms) and the status poll (+50 ms)
        // each sent the event, 50 ms apart and in the middle of iDrive's page transition; in the log of 2026-11-09 the
        // first ignored event was exactly such a pair. One event per second at most.
        const long long tm=now_ms();
        if(tm-lastHoldMs<1000){plog("hold skipped (one was just sent)");return;}
        lastHoldMs=tm;lastAutoHold=now_s();
        long t=now_s();
        if(t-window>=60){window=t;holds=0;}
        if(counted&&++holds>10){plog("hold refused by loop guard (10/min)");touch(kHidden);return;}
        if(!opened){
            openPending=true;
            plog("open app before TerminalUI",kEvOpenApp);
            app->triggerEvent(kEvOpenApp);
            verify();
            return;
        }
        // car 2026-11-09: iDrive sometimes ignores 52 for the rest of the drive (entry page shown, picture hidden): after
        // an ignored attempt the next one uses 54 (to hold state 13), then 52 again, ...
        if(ignoredHolds!=evIgnoredSeen){evIgnoredSeen=ignoredHolds;evUses=kEvPoolUses;}   // ignored: next event
        if(evUses>=kEvPoolUses){evIdx=(evIdx+1)%kEvPoolCount;evUses=0;}
        ++evUses;
        const unsigned ev=kEvPoolFirst+evIdx;
        plog(why,(int)holds);
        plog("  focus event",(int)ev);
        plog("  ms since the last focus change",(int)(tm-lastFocusMs>100000?100000:tm-lastFocusMs));
        app->triggerEvent(ev);
        verify();
    }
    // HMI thread, every 500 ms while our page has focus: status text; a slow retry (every 10 s) when the entry page shows
    // while Android Auto runs and the last hold attempt did not take
    void run() {
        if(stopping||!app){polling=false;return;}
        if(!entryFocused&&!settingsFocused&&!holdFocused()){polling=false;return;}
        unsigned text=readStatus(&running);
        if(text!=shownText){bmw::TextID tx(text);app->updateModel(kStatusModel,tx);shownText=text;}
        int mode=modeIs169()?1:2;
        if(mode!=shownMode){
            bmw::TextID a(mode==1?kTxt169On:kTxt169),b(mode==2?kTxtWideOn:kTxtWide);
            app->updateModel(kModel169,a);app->updateModel(kModelWide,b);shownMode=mode;
        }
        int boot=bootOn()?1:2;
        if(boot!=shownBoot){bmw::TextID tb(boot==1?kTxtBootOn:kTxtBootOff);app->updateModel(kBootModel,tb);shownBoot=boot;}
        int prompts=access(kPromptsOff,F_OK)!=0?1:2;
        if(prompts!=shownPrompts){bmw::TextID tx(prompts==1?kTxtPromptsOn:kTxtPromptsOff);app->updateModel(kPromptsModel,tx);shownPrompts=prompts;}
        long t=now_s();
        if(running&&entryFocused&&!holdFocused()&&t-lastAutoHold>=10){lastAutoHold=t;hold("hold (entry page, retry)");}
        app->post(this,500);
    }
    void startPolling(unsigned delay) { if(!polling&&!stopping){polling=true;app->post(this,delay);} }
    static bool entryFocus(void* self,const bmw::Parcel& p) {
        Entry* e=static_cast<Entry*>(self);
        bool focused=false;p.readBool(focused);
        if(focused&&!e->entryFocused)e->entrySinceMs=now_ms();
        e->entryFocused=focused;e->lastFocusMs=now_ms();
        e->target.start();
        plog("entry focus",focused);
        if(focused){g_entrySeen=true;e->opened=true;}
        if(focused&&!e->stopping){
            e->back.settings=false;
            if(!e->exitPending&&!g_pdcActive)unlink(kLeave);  // the driver came back on purpose
            // User report 2026-11-19: "shows connected but does not open when clicking Android Auto". After popups /
            // side panels the 10-per-minute loop guard was used up and refused every hold, also the one the driver asked
            // for by opening the page. The guard is for automatic loops: an entry that our own hold event did not cause
            // (none in the last 3 s) starts a fresh minute.
            // at most once a minute, so a slow automatic loop (entry page every few seconds) is still stopped
            if(now_ms()-e->lastHoldMs>3000&&e->holds&&now_s()-e->lastGuardReset>=60){
                plog("entry by the driver: loop guard reset",(int)e->holds);e->holds=0;e->window=now_s();e->lastGuardReset=now_s();}
            if(readStatus(&e->running)==kTxtServiceDown)launchService();   // service not running: start it now
            e->startPolling(50);
            if(e->running)e->check(e->openPending?1100:30);
            e->openPending=false;
        }
        return true;
    }
    static bool settingsFocus(void* self,const bmw::Parcel& p) {
        Entry* e=static_cast<Entry*>(self);
        bool focused=false;p.readBool(focused);
        e->settingsFocused=focused;
        if(focused&&!e->stopping){
            e->back.settings=true;
            e->showUntilMs=0;e->showRetryAtMs=0;g_pdcFromAa=false;
            touch(kLeave);touch(kHidden);
            e->startPolling(50);
        }
        return true;
    }
    // mode pages 30 / 31: store the mode, restart the service, back to page 10
    static bool mode169Focus(void* self,const bmw::Parcel& p) { return modeFocus(static_cast<Entry*>(self),p,true); }
    static bool modeWideFocus(void* self,const bmw::Parcel& p) { return modeFocus(static_cast<Entry*>(self),p,false); }
    static bool modeFocus(Entry* e,const bmw::Parcel& p,bool split) {
        bool focused=false;p.readBool(focused);
        plog(split?"mode page split screen focus":"mode page full width focus",focused);
        if(focused&&!e->stopping){
            if(e->transientEntryAction())plog("picture mode ignored during entry transition");
            else{setMode(split);e->shownMode=0;}
            e->app->post(&e->back,400);
        }
        return true;
    }
    // Page 35 toggles automatic connection; never apply a restored or transient action.
    static bool bootFocus(void* self,const bmw::Parcel& p) {
        Entry* e=static_cast<Entry*>(self);
        bool focused=false;p.readBool(focused);
        plog("automatic connection page focus",focused);
        if(!focused||e->stopping)return true;
        const long long tm=now_ms();
        if(!g_entrySeen)plog("automatic connection ignored: restored state",0);
        else if(e->transientEntryAction())plog("automatic connection ignored during entry transition",0);
        else if(tm-e->lastBootToggleMs<2000)plog("automatic connection ignored: switched just before",0);
        else{
            e->lastBootToggleMs=tm;
            if(bootOn()){
                int fd=open(kGateOn,O_WRONLY|O_CREAT|O_TRUNC,0644);
                if(fd<0)plog("automatic connection: cannot disable",errno); else close(fd);
            }else if(unlink(kGateOn)!=0)plog("automatic connection: cannot enable",errno);
            plog("automatic connection now",bootOn()?1:0);
        }
        e->shownBoot=0;e->app->post(&e->back,400);
        return true;
    }
    static bool connectFocus(void* self,const bmw::Parcel& p) {
        Entry* e=static_cast<Entry*>(self);
        bool focused=false;p.readBool(focused);
        if(!focused||e->stopping)return true;
        if(!g_entrySeen||e->transientEntryAction())plog("connect ignored: restored or transient state");
        else{
            int fd=open(kRequest,O_WRONLY|O_CREAT|O_TRUNC,0644);
            if(fd<0)plog("connect: cannot write request",errno);
            else{close(fd);plog("connect requested");}
        }
        e->app->post(&e->back,400);
        return true;
    }
    static bool promptsFocus(void* self,const bmw::Parcel& p) {
        Entry* e=static_cast<Entry*>(self);
        bool focused=false;p.readBool(focused);
        if(!focused||e->stopping)return true;
        const long long tm=now_ms();
        if(!g_entrySeen||e->transientEntryAction())plog("prompts setting ignored: restored or transient state");
        else if(tm-e->lastPromptsToggleMs<2000)plog("prompts setting ignored: switched just before");
        else{
            e->lastPromptsToggleMs=tm;
            if(access(kPromptsOff,F_OK)!=0){
                int fd=open(kPromptsOff,O_WRONLY|O_CREAT|O_TRUNC,0644);
                if(fd<0)plog("prompts setting: cannot disable",errno);else close(fd);
            }else if(unlink(kPromptsOff)!=0)plog("prompts setting: cannot enable",errno);
        }
        e->shownPrompts=0;e->app->post(&e->back,400);
        return true;
    }
    static bool restartFocus(void* self,const bmw::Parcel& p) {
        Entry* e=static_cast<Entry*>(self);
        bool focused=false;p.readBool(focused);
        plog("restart page focus",focused);
        if(focused&&!e->stopping){
            if(e->transientEntryAction())plog("service restart ignored during entry transition");
            else{
                restartService(0);
                e->holds=0;e->window=now_s();
            }
            e->app->post(&e->back,400);
        }
        return true;
    }
    long long showUntilMs;   // a show request was handled: until then, a lost focus is taken back once (Checker)
    // car 2026-11-18: iDrive ignores every second focus event (after one that took, the next is ignored; after an ignored
    // one, the other event number takes). A show request's event is checked ~1.1 s later (TargetPoll) and, not taken,
    // sent again at once with the other number instead of hiding after the Verifier's 5 s. Once: the retry itself gets
    // no retry (car 2026-11-18: retrying the retry sent an event every 1.26 s for as long as iDrive ignored them all).
    long long showRetryAtMs;
    unsigned evIdx,evUses,evIgnoredSeen;   // focus event pool (kEvPoolFirst..): current event, its uses, ignoredHolds seen
    bool exitPending;
    long long exitDeadlineMs,exitRetryMs;
    unsigned exitUses;
    void exitHome() {
        if(exitUses>=100){plog("exit to iDrive: focus event pool exhausted",0);return;}
        const unsigned ev=720+(exitUses++%10);
        plog("exit to iDrive: main menu focus event",(int)ev);
        app->triggerEvent(ev);
    }
    void showHold(const char* why,bool retry=true) {
        const long long before=lastHoldMs;
        hold(why,false);
        if(retry&&lastHoldMs!=before)showRetryAtMs=lastHoldMs+1100;   // only when an event actually went out
    }
    static bool holdFocus(void* self,const bmw::Parcel& p) {
        HoldSlot* s=static_cast<HoldSlot*>(self); Entry* e=s->e;
        bool focused=false;p.readBool(focused);
        if(!focused&&e->holdFocused()&&access(kHidden,F_OK)!=0&&access(kLeave,F_OK)!=0)
            g_projectionLostMs=now_ms();
        if(focused)g_projectionLostMs=-100000;
        if(focused)e->focusMask|=1u<<s->idx; else e->focusMask&=~(1u<<s->idx);
        e->lastFocusMs=now_ms();
        plog(focused?"hold focus 1, level":"hold focus 0, level",(int)s->idx);
        e->target.start();
        if(focused&&!e->exitPending&&!g_pdcActive){
            e->back.settings=false;
            e->opened=true;e->openPending=false;
            unlink(kLeave);unlink(kHidden);unlink(kTuiKey);unlink(kRekey);
            e->ignoredHolds=0;e->startPolling(500);
            e->fullscreen(true);
            e->keyWatch.start();
        }
        else if(focused&&g_pdcActive)touch(kHidden);
        else e->check(150);            // decide after the HMI has finished its transition (see Checker)
        return true;
    }
};
void KeyWatch::start() { if(!pending&&e&&e->app&&!e->stopping){pending=true;e->app->post(this,100);} }
void KeyWatch::run() {
    pending=false;
    if(!e||e->stopping||!e->app||!e->holdFocused())return;
    if(unlink(kTuiKey)==0){
        e->fullscreen(false);
        int fd=open(kRekey,O_WRONLY|O_CREAT|O_TRUNC,0644);
        if(fd<0)plog("TerminalUI: cannot acknowledge key",errno);
        else close(fd);
    }
    start();
}
bool tuiAction(void*,const bmw::Parcel&) { return true; }
bool openAppAction(void*,const bmw::Parcel&) { plog("combined app-open action"); return true; }
void TargetPoll::run() {
    if(!app||!e||e->stopping){active=false;return;}
    bool running=false;
    readStatus(&running);
    if(g_pdcActive){e->showUntilMs=0;e->showRetryAtMs=0;}
    const int want=running&&!g_pdcActive?(int)(kHoldState+kHoldCount-1):(int)kEntryState;
    if(want!=target){app->updateModel(kTargetModel,want);target=want;plog("entry target ->",want);}
    long long exitDeadline=0;
    if(takeExitRequest(&exitDeadline)){
        if(!running||access(kHidden,F_OK)==0)plog("exit to iDrive ignored: projection not visible",0);
        else if(!e->exitPending){
            int fd=open(kLeave,O_WRONLY|O_CREAT|O_TRUNC,0644);
            if(fd<0)plog("exit to iDrive: cannot write leave flag",errno);
            else{
                close(fd);
                unlink(kShowRequest);unlink(kPdcReturn);unlink(kTuiKey);unlink(kRekey);cancelPdc();
                e->showUntilMs=0;e->showRetryAtMs=0;g_pdcFromAa=false;
                const long long tm=now_ms();
                e->exitPending=true;e->exitRetryMs=tm+1100;
                e->exitDeadlineMs=exitDeadline-500<tm+3000?exitDeadline-500:tm+3000;
                if(e->holdFocused())e->fullscreen(false);
                e->exitHome();
                if(!e->holdFocused())e->check(150);
            }
        }
    }
    if(unlink(kShowRequest)==0){
        cancelPdc();unlink(kPdcReturn);
        // NAV (car 2026-11-18): iDrive opens its navigation ~1.3 s after the key, after the show request has already
        // brought Android Auto back, and so took the screen again; with Android Auto already on screen (NAV pressed in
        // Android Auto) it always did. For 4 s the Checker takes the focus back once more.
        if(g_pdcActive){plog("show request ignored: parking assistant active",0);}
        else {
            if(e->exitPending){e->exitPending=false;unlink(kLeave);plog("exit to iDrive cancelled by show request",0);}
            if(running)e->showUntilMs=now_ms()+4000;
            unlink(kLeave);                    // an iDrive key from before this request (written also while hidden)
            if(!running)plog("show request ignored: Android Auto not running",0);
            else if(e->holdFocused()){
                unlink(kHidden);e->fullscreen(true);e->keyWatch.start();
                plog("show request: hold state already focused",0);
            }
            else e->showHold("show request");
        }
    }
    if(unlink(kPdcReturn)==0){
        if(g_pdcActive||access(kLeave,F_OK)==0||e->exitPending||!running)
            plog("parking return cancelled",0);
        else if(!e->holdFocused()){
            cancelPdc();
            pdcToken=now_ms();pdcAtMs=pdcToken+3000;
            int fd=open(kPdcMenuTmp,O_WRONLY|O_CREAT|O_TRUNC,0644);
            if(fd<0)plog("parking return: cannot request MENU",errno);
            else{
                char text[40];const int n=snprintf(text,sizeof(text),"%lld\n",pdcToken);
                const bool written=write(fd,text,(size_t)n)==n;
                const bool ok=close(fd)==0 && written && rename(kPdcMenuTmp,kPdcMenu)==0;
                if(ok)pdcStep=1;
                else{unlink(kPdcMenuTmp);plog("parking return: cannot write MENU request",errno);}
            }
        }else{
            unlink(kHidden);e->fullscreen(true);e->keyWatch.start();
            plog("parking return: hold state still focused",0);
        }
    }
    if(pdcStep){
        const long long now=now_ms();
        if(g_pdcActive||access(kLeave,F_OK)==0||e->exitPending||!running){
            plog("parking MENU return cancelled",0);cancelPdc();
        }else if(pdcStep==1){
            int fd=open(kPdcMenuAck,O_RDONLY);
            if(fd>=0){
                char text[40];const ssize_t n=read(fd,text,sizeof(text)-1);
                close(fd);unlink(kPdcMenuAck);
                if(n>=0)text[n]=0;
                long long ack=0;char extra;
                const bool valid=n>0&&sscanf(text,"%lld %c",&ack,&extra)==1;
                if(valid&&ack==pdcToken){pdcStep=2;pdcAtMs=now+900;}
                else plog("parking return: stale MENU acknowledgement",0);
            }
            if(pdcStep==1&&now>=pdcAtMs){plog("parking return: MENU timed out",0);cancelPdc();}
        }else if(now>=pdcAtMs){
            if(!e->holdFocused()){
                if(now-e->lastHoldMs<1000)pdcAtMs=e->lastHoldMs+1000;
                else{e->showHold("parking return after MENU");cancelPdc();}
            }else cancelPdc();
        }
    }
    if(e->exitPending&&now_ms()>=e->exitDeadlineMs){
        e->exitPending=false;unlink(kLeave);
        if(e->holdFocused())e->fullscreen(true);
        plog("exit to iDrive failed: HMI did not leave the hold state",0);
    }else if(e->exitPending&&e->exitRetryMs&&now_ms()>=e->exitRetryMs){
        e->exitRetryMs=0;
        if(e->holdFocused())e->exitHome();
        else e->check(0);
    }
    if(e->showRetryAtMs&&now_ms()>=e->showRetryAtMs){
        e->showRetryAtMs=0;
        // the driver left Android Auto with an iDrive key in between (car 2026-11-18: RADIO right after NAV was pulled
        // back): no retry, no follow-up
        if(access(kLeave,F_OK)==0){e->showUntilMs=0;plog("show request retry dropped: Android Auto left",0);}
        else if(running&&!e->holdFocused()){
            ++e->ignoredHolds;                                     // next event: the other number
            e->showHold("show request not taken -> other focus event",false);
        }
    }
    app->post(this,250);   // 250 ms: show requests (NAV key, parking assistant) take effect quickly
}
void Checker::run() {
    pending=false;
    if(!e||e->stopping||!e->app||e->holdFocused())return;    // BACK only climbed one hold level: nothing to do
    readStatus(&e->running);
    if(e->exitPending||unlink(kLeave)==0){unlink(kLeave);e->exitPending=false;e->target.cancelPdc();plog("check: leave iDrive page");g_pdcFromAa=false;g_projectionLostMs=-100000;touch(kHidden);e->showUntilMs=0;e->showRetryAtMs=0;return;}
    if(g_pdcActive){touch(kHidden);e->showUntilMs=0;e->showRetryAtMs=0;return;}
    if(e->running&&now_ms()<e->showUntilMs){
        const long long wait=1000-(now_ms()-e->lastHoldMs);       // hold() sends at most one event per second
        if(wait>0){e->check((unsigned)wait+50);plog("check: focus taken after a show request, hold in ms",(int)wait);return;}
        e->showUntilMs=0;
        e->showHold("check: focus taken after a show request (NAV: iDrive navigation) -> hold");
        return;
    }
    if(e->running&&e->entryFocused){e->hold("check: entry page reached -> hold");return;}
    plog("check: page left");
    touch(kHidden);                                        // the page was left: hide the picture
}
void Verifier::run() {
    pending=false;
    if(!e||e->stopping||!e->app||e->holdFocused())return;
    plog("verify: no hold state focused -> hide");
    ++e->ignoredHolds;
    touch(kHidden);
}
// --- "Restart system" (moved from the NbtReboot plugin, 2026-11-12) ---------------------------------------------------
// Page 33 asks ("Restart the head unit now?"), its only button leads to the inert page 34. When page 34 gets the focus,
// nbt_reset from the package sends UDS 11 01 (hardReset) to the head unit through the gateway's HSFZ port, the same
// request as Tool32's STEUERGERAETE_RESET (car 2026-11-12: accepted, the head unit rebooted). No HMI process is touched.
// Guards (the HMI may restore the last page after a reboot, which must never restart the head unit again):
//   - nothing within the first 30 s after boot (kept here: a mistake would be a reboot loop)
//   - only when page 33 got the focus less than 2 minutes before (the driver opened it and pushed the button)
//   - at most one start per 30 s (lifted again when the attempt failed)
// Page 34 says why nothing happens: a guard's reason, or nbt_reset's result. nbt_reset runs through /bin/sh, which
// writes its exit code to /fs/ram3/nbt-reboot.rc; a Runnable on the HMI thread polls that file every 500 ms for 20 s.
// The gateway address comes from the file "gateway" in the package (one line, e.g. 169.254.102.32); without it
// nbt_reset tries the HSFZ broadcast. nbt_reset's output: /fs/ram3/nbt-reboot.log.
const unsigned kSysAskState=33, kSysGoState=34, kSysModel=85;
enum { kTxtSysRestarting=24, kTxtSysTooEarly=25, kTxtSysRunning=26, kTxtSysOpenAgain=27, kTxtSysNoGateway=28,
       kTxtSysRefused=29, kTxtSysNoAnswer=30 };
const char* const kSysRc="/fs/ram3/nbt-reboot.rc";
const char* const kSysLog="/fs/ram3/nbt-reboot.log";
const char* const kSysTool="/var/opt/hmi/data/rw/NbtAndroidAutoRT/nbt_reset";
const char* const kSysGatewayFile="/var/opt/hmi/data/rw/NbtAndroidAutoRT/gateway";
const long kSysBootGuard=30, kSysAskWindow=120, kSysRepeatGuard=30;
long g_sysAsk=-100000, g_sysLastRun=-100000;
bmw::PluginApp* g_sysApp=0;
void sysShow(unsigned text) { if(g_sysApp){bmw::TextID tx(text);g_sysApp->updateModel(kSysModel,tx);} }

// first line of the gateway file, digits and dots only; empty if missing
void sysGateway(char* out,size_t size) {
    out[0]=0;
    int fd=open(kSysGatewayFile,O_RDONLY);
    if(fd<0)return;
    char buf[32]; ssize_t n=read(fd,buf,sizeof(buf)-1); close(fd);
    if(n<=0)return;
    size_t i=0;
    while(i<(size_t)n&&i+1<size&&((buf[i]>='0'&&buf[i]<='9')||buf[i]=='.')){out[i]=buf[i];++i;}
    out[i]=0;
}

bool sysRunReset() {
    char gw[20]; sysGateway(gw,sizeof(gw));
    int out=open(kSysLog,O_WRONLY|O_CREAT|O_APPEND,0644);
    int nul=open("/dev/null",O_RDWR);
    if(nul<0){if(out>=0)close(out);return false;}
    int fdmap[3]={nul,out>=0?out:nul,out>=0?out:nul};
    struct inheritance inh;
    memset(&inh,0,sizeof(inh));
    inh.flags=SPAWN_SETGROUP|SPAWN_SETSIGDEF|SPAWN_SETSIGMASK|SPAWN_NOZOMBIE;
    inh.pgroup=SPAWN_NEWPGROUP;
    sigfillset(&inh.sigdefault);
    sigemptyset(&inh.sigmask);
    // through /bin/sh only to get the exit code into kSysRc (gw: digits and dots only, see sysGateway)
    char cmd[256];
    snprintf(cmd,sizeof(cmd),"%s %s; echo $? > %s",kSysTool,gw,kSysRc);
    char* argv[]={(char*)"/bin/sh",(char*)"-c",cmd,0};
    // the HMI's own environment: its LD_LIBRARY_PATH finds libsocket.so.3 (car 2026-11-12: with PATH only, the loader
    // failed with "Could not load library libsocket.so.3")
    bool ok=spawn("/bin/sh",3,fdmap,&inh,argv,environ)>=0;
    close(nul);
    if(out>=0)close(out);
    return ok;
}

// HMI thread: waits for nbt_reset's exit code and shows the result on page 34
class SysPoll : public bmw::Runnable {
public:
    long started; bool active;
    SysPoll():started(0),active(false) {}
    void start() { started=mono_s(); if(!active&&g_sysApp){active=true;g_sysApp->post(this,500);} }
    void run() {
        active=false;
        if(!g_sysApp)return;
        int fd=open(kSysRc,O_RDONLY);
        if(fd<0){
            if(mono_s()-started<20){active=true;g_sysApp->post(this,500);return;}
            plog("system restart: no result from nbt_reset within 20 s",0);
            sysShow(kTxtSysNoAnswer);g_sysLastRun=-100000;
            return;
        }
        char buf[8]; ssize_t n=read(fd,buf,sizeof(buf)-1); close(fd);
        int rc=n>0&&buf[0]>='0'&&buf[0]<='9'?buf[0]-'0':-1;
        if(rc==0){plog("system restart: reset accepted",0);return;}     // the head unit restarts: "Restarting ..." stays
        plog("system restart failed, nbt_reset exit",rc);
        sysShow(rc==2?kTxtSysRefused:rc==3?kTxtSysNoAnswer:kTxtSysNoGateway);
        g_sysLastRun=-100000;                                          // failed: a new attempt is allowed at once
    }
};
SysPoll g_sysPoll;

int g_sysHandlerObject=0;   // a null delegate object makes the HMI skip the handler (car 2026-11-12)
bool sysAskFocus(void*,const bmw::Parcel& p) {
    bool focused=false;p.readBool(focused);
    if(focused){g_sysAsk=mono_s();plog("system restart page focus",1);}
    return true;
}
bool sysGoFocus(void*,const bmw::Parcel& p) {
    bool focused=false;p.readBool(focused);
    if(!focused)return true;
    const long t=mono_s();
    if(t<kSysBootGuard){plog("system restart ignored: less than 30 s after boot",0);sysShow(kTxtSysTooEarly);return true;}
    if(t-g_sysAsk>kSysAskWindow){plog("system restart ignored: page 33 not opened just before",0);sysShow(kTxtSysOpenAgain);return true;}
    if(t-g_sysLastRun<kSysRepeatGuard){plog("system restart ignored: already started",0);sysShow(kTxtSysRunning);return true;}
    g_sysLastRun=t;
    plog("system restart requested, running nbt_reset",0);
    sysShow(kTxtSysRestarting);
    unlink(kSysRc);
    if(!sysRunReset()){plog("system restart: could not start nbt_reset",0);sysShow(kTxtSysNoGateway);g_sysLastRun=-100000;return true;}
    g_sysPoll.start();
    return true;
}

Entry entry;
bool created=false;
bmw::IPluginApp* create(bmw::IDispatcher& d,const char* name,const bmw::Bundle& p,const bmw::Bundle& c) {
    if(created)return 0;
    bmw::PluginApp* app=new bmw::PluginApp(d,bmw::BasicString<char>(name),p,c);
    entry.app=app;entry.stopping=false;entry.polling=false;entry.checker.e=&entry;entry.checker.pending=false;entry.verifier.e=&entry;entry.verifier.pending=false;
    entry.focusMask=0;entry.opened=false;entry.openPending=false;entry.settingsFocused=false;entry.back.settings=false;
    entry.keyWatch.e=&entry;entry.keyWatch.pending=false;
    g_pdcActive=false;g_pdcFromAa=false;g_pdcLastState=-1;g_projectionLostMs=-100000;
    bmw::ActionDelegate onEntry={&entry,&Entry::entryFocus};
    app->addHandler(kEntryState,kFocus,onEntry);
    entry.back.app=app;entry.shownMode=0;
    entry.target.app=app;entry.target.e=&entry;entry.target.active=false;entry.target.target=kEntryState;
    bmw::ActionDelegate on169={&entry,&Entry::mode169Focus};
    bmw::ActionDelegate onWide={&entry,&Entry::modeWideFocus};
    app->addHandler(kMode169State,kFocus,on169);
    app->addHandler(kModeWideState,kFocus,onWide);
    bmw::ActionDelegate onRestart={&entry,&Entry::restartFocus};
    app->addHandler(kRestartState,kFocus,onRestart);
    bmw::ActionDelegate onBoot={&entry,&Entry::bootFocus};
    app->addHandler(kBootState,kFocus,onBoot);
    bmw::ActionDelegate onConnect={&entry,&Entry::connectFocus};
    app->addHandler(kConnectState,kFocus,onConnect);
    bmw::ActionDelegate onSettings={&entry,&Entry::settingsFocus};
    app->addHandler(kSettingsState,kFocus,onSettings);
    bmw::ActionDelegate onPrompts={&entry,&Entry::promptsFocus};
    app->addHandler(kPromptsState,kFocus,onPrompts);
    bmw::ActionDelegate onTui={&entry,&tuiAction},onOpenApp={&entry,&openAppAction};
    app->addHandler(kTuiAction,onTui);
    app->addHandler(kOpenAppAction,onOpenApp);
    entry.shownBoot=0;entry.shownPrompts=0;
    for(unsigned i=0;i<kHoldCount;++i){
        bmw::ActionDelegate onHold={&entry.slots[i],&Entry::holdFocus};
        app->addHandler(kHoldState+i,kFocus,onHold);
    }
    g_sysApp=app;
    bmw::ActionDelegate onSysAsk={&g_sysHandlerObject,&sysAskFocus};
    bmw::ActionDelegate onSysGo={&g_sysHandlerObject,&sysGoFocus};
    app->addHandler(kSysAskState,kFocus,onSysAsk);
    app->addHandler(kSysGoState,kFocus,onSysGo);
    created=true;
    // iDrive restarted without a head-unit boot (user report: "one time the entire iDrive rebooted"): /fs/ram3 survives
    // an HMI restart, so a marker from an earlier load means HmiMain3D started again. boot.sh's watcher then saves an
    // incident snapshot (QNX system log) for the next log pull.
    if(access("/fs/ram3/nbt-aa-plugin-loaded",F_OK)==0){plog("HMI restarted: plugin loaded again in this boot");touch("/fs/ram3/nbt-aa-hmi-restart");}
    touch("/fs/ram3/nbt-aa-plugin-loaded");
    touch(kHidden);   // nothing is shown before the page is opened
    unlink(kShowRequest);                       // a request left from before this HMI start
    unlink(kPdcReturn);
    entry.target.cancelPdc();
    unlink(kExitToIdrive);
    plog("app start at create",app->start()?1:0);
    entry.target.active=true;app->post(&entry.target,5000);   // show requests (Start at boot) before the page is opened
    g_cds.app=app;app->post(&g_cds,3000);
    {
        pthread_attr_t at; pthread_t th;
        pthread_attr_init(&at); pthread_attr_setdetachstate(&at,PTHREAD_CREATE_DETACHED);
        pthread_create(&th,&at,autostartThread,0);
        pthread_attr_destroy(&at);
    }
    return reinterpret_cast<bmw::IPluginApp*>(app);
}
void destroy(bmw::IPluginApp* p) {
    if(!created)return;
    entry.stopping=true;
    touch(kHidden);
    entry.checker.e=0;entry.keyWatch.e=0;entry.verifier.e=0;entry.back.app=0;entry.target.app=0;g_sysApp=0;
    delete reinterpret_cast<bmw::PluginApp*>(p);   // native handler drops the queued runnable (entry is static)
    entry.app=0;
    created=false;
}
}
struct PluginAppInfo {
    uint16_t major,minor;const char* name;const char* vendor;
    bmw::IPluginApp*(*create)(bmw::IDispatcher&,const char*,const bmw::Bundle&,const bmw::Bundle&);
    void(*destroy)(bmw::IPluginApp*);
};
#ifndef NBT_HOST_TEST
typedef char InfoSize[(sizeof(PluginAppInfo)==20)?1:-1];
#endif
extern "C" { PluginAppInfo pluginAppInfo={1,0,"NbtAndroidAuto","NBT-Project",create,destroy}; }
