// libNbtAndroidAuto.so - the "Android Auto" entry under Multimedia (HMI plugin, in the installed package).
//
// The picture is not drawn by this page: nbt_hwvideo shows the stock video window in front of the HMI. This page
//   - opening it creates /fs/ram3/nbt-aa-request (native_service waits for it only with gate.mode, now opt-in: $P/gate-on)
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
//   - BACK (or a tilt iDrive treats as back) pops iDrive from 13 to the entry page 10: while Android Auto runs the press
//     belonged to the phone, so iDrive is put straight back on 13 (the presenter waits 300 ms before hiding: no blink).
//   - MENU / MEDIA / NAV / COM / MAP / OPTION leave the page the iDrive way: the overlay hides, the session keeps running
//     in the background. Multimedia -> Android Auto opens settings; "Open Android Auto" shows the running session.
//   - "Show first session" checkbox controls whether nbt_knob brings the first session after boot to the front.
//   - "Restart system" (page 33 asks, its button leads to the inert page 34): reboots the head unit with nbt_reset
//     (UDS 11 01 through the gateway), formerly the separate NbtReboot plugin ("Restart iDrive" under Multimedia).
// Hold states 13..20 are nested (see "hold states" below). Loop guard: at most 10 hold events per minute.
// The PluginApp constructor, focus handlers and post() were tested on the original NBT HMI.
// Checked in this car's libraries: PluginApp::triggerEvent(unsigned), updateModel(unsigned, TextID const&),
// TextID(unsigned) = ID(id, 0x28) (libCoreFramework.A.so); focusEvent/parentId are known to this HmiMain3D.
#include "nbt_image_abi.hpp"
#include "../../toolchain/framework-api/include/bmw/hmi.hpp"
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
#include <new>
extern char** environ;
namespace bmw {
class IPluginApp;
}
namespace {
const char* const kRequest="/fs/ram3/nbt-aa-request";
const char* const kHidden="/fs/ram3/nbt-aa-hidden";
const char* const kState="/fs/ram3/nbt-aa-state";
const char* const kLeave="/fs/ram3/nbt-aa-leave";
const char* const kExitToIdrive="/fs/ram3/nbt-aa-exit-to-idrive";
// BACK (car 2026-11-17): iDrive's BACK goes back in iDrive's history, also from the deepest hold level (log: "hold focus
// 0, level 7" -> "page left", never level 6), so it left Android Auto while the phone went back as well. nbt_knob writes
// this flag on BACK or tilt left while the picture is on screen; when the page is left within 2 s of it, the Checker
// brings Android Auto back with one hold event (hold(): 1 per s, 10 per minute).
const char* const kBackKey="/fs/ram3/nbt-aa-back";
const unsigned kEntryState=10, kHoldState=13, kEvHold=52, kFocus=1, kVisible=11, kStatusModel=4;
const unsigned kEvEntry=53;
const unsigned kRestartState=32;                     // "Android Auto neu starten" -> inert page 32, back to 10
const unsigned kSysAskState=33, kSysGoState=34, kSysModel=85;
const unsigned kBootAction=90, kBootModel=91;
const char* const kBootOff="/var/opt/hmi/data/rw/NbtAndroidAutoRT/start-at-boot.off";
const unsigned kEvHoldAlt=54;                        // focus event to hold state 13 (fallback when 52 is ignored)
// The real reason iDrive "ignored" 52 / 54 (car 2026-11-18, HmiMain3D CFocusEvent::perform @0x88fd70b): every focus
// event object counts its performs and refuses from the 12th on ("FocusEvent counter > 10"; never reset, only apps with
// the RHMI permission rhmi.unlimitedfocusevents are exempt). So the XML has a pool of 500 focus events (200..699, all
// to hold state 13); hold() uses each 10 times, then the next, and moves on at once after an ignored one.
const unsigned kEvPoolFirst=200, kEvPoolCount=500, kEvPoolUses=10;   // 500 (user 2026-11-18: long drives), was 100
// text ids in NbtAndroidAuto_ALL_Texts.zip (make_aa_entry_resources.py)
enum { kTxtConnectUsb=2, kTxtNoPhone=3, kTxtStarting=4, kTxtRunning=5, kTxtReplug=6, kTxtUnsupported=7,
       kTxtServiceDown=8, kTxtSeveral=9,
       kTxtUsbSetup=35, kTxtVersion=36, kTxtTls=37,
       kTxtDiscovery=38, kTxtVideoUnconfirmed=39, kTxtClockInvalid=40 };
void touch(const char* path) { int fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0644); if(fd>=0)close(fd); }
bool recentBack() { struct stat st; return stat(kBackKey,&st)==0&&time(0)-st.st_mtime<=2; }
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
const char* const kPkg="/var/opt/hmi/data/rw/NbtAndroidAutoRT";
long g_lastRestart=0;
// A real button press follows entry page focus, unlike a settings page restored by the HMI at boot.
bool g_entrySeen=false;
void plog(const char* what,int a);
// restart of the Android Auto service (not the head unit): stop native_service, wait for its lock to go, run boot.sh.
void restartService() {
    long t=mono_s();
    if(!g_entrySeen){plog("restart ignored: page 10 not opened in this boot (restored state)",0);return;}
    if(g_lastRestart&&t-g_lastRestart<10){plog("restart ignored: less than 10 s after the last one",0);return;}
    g_lastRestart=t;
    int nul=open("/dev/null",O_RDWR);
    if(nul<0)return;
    int fdmap[3]={nul,nul,nul};
    struct inheritance inh;
    memset(&inh,0,sizeof(inh));
    inh.flags=SPAWN_SETGROUP|SPAWN_SETSIGDEF|SPAWN_SETSIGMASK|SPAWN_NOZOMBIE;
    inh.pgroup=SPAWN_NEWPGROUP;
    sigfillset(&inh.sigdefault);
    sigemptyset(&inh.sigmask);
    char cmd[1024];
    snprintf(cmd,sizeof(cmd),"cd %s || exit 1; "
             "slay -f -Q -s TERM native_service; i=0; l=/fs/ram3/nbt-aa-native/service.lock; "
             "while test -e $l -a $i -lt 60; do p=`sed 1q $l 2>/dev/null`; "
             "case \"$p\" in ''|*[!0-9]*|0|1) ;; *) kill -0 \"$p\" 2>/dev/null || break ;; esac; "
             "sleep 1; i=$((i+1)); done; if test -e $l; then p=`sed 1q $l 2>/dev/null`; "
             "case \"$p\" in ''|*[!0-9]*|0|1) live=yes ;; "
             "*) if kill -0 \"$p\" 2>/dev/null; then live=yes; else live=no; fi ;; esac; "
             "if test \"$live\" = yes; then "
             "echo 'native_service did not stop; restart cancelled' >> /fs/ram3/nbt-aa-boot.log; exit 1; fi; "
             "fi; "
             "sh %s",kPkg,kBoot);
    char* argv[]={(char*)"/bin/sh",(char*)"-c",cmd,0};
    // restart.sh of the package (2026-11-09) does the same after a diagnostic snapshot; the inline command is the fallback
    const char* const script="/var/opt/hmi/data/rw/NbtAndroidAutoRT/restart.sh";
    char* argvScript[]={(char*)"/bin/sh",(char*)script,0};
    char* envp[]={(char*)"PATH=/bin:/usr/bin:/sbin:/usr/sbin:/opt/sys/bin",0};
    spawn("/bin/sh",3,fdmap,&inh,access(script,R_OK)==0?argvScript:argv,envp);
    close(nul);
}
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
bool readBootSetting(bool& enabled) {
    if(access(kBootOff,F_OK)==0){enabled=false;return true;}
    if(errno==ENOENT){enabled=true;return true;}
    plog("cannot read first-session setting",errno);
    return false;
}
// reads native_service's public status; returns the text to show, *running = Android Auto session active
unsigned readStatus(bool* running) {
    *running=false;
    struct stat st;
    if(stat(kState,&st)!=0||time(0)-st.st_mtime>8) return kTxtServiceDown;   // rewritten every 2 s while alive
    char buf[160]; int fd=open(kState,O_RDONLY); if(fd<0) return kTxtServiceDown;
    ssize_t n=read(fd,buf,sizeof(buf)-1); close(fd); if(n<=0) return kTxtServiceDown; buf[n]=0;
    const bool phone=strstr(buf,"phone=1")!=0;
    if(strstr(buf,"state=running")){
        *running=true;
        return strstr(buf,"\nsetup=video_unconfirmed\n")?kTxtVideoUnconfirmed:kTxtRunning;
    }
    if(strstr(buf,"state=connecting")){
        if(strstr(buf,"\nsetup=version\n"))return kTxtVersion;
        if(strstr(buf,"\nsetup=tls\n"))return kTxtTls;
        if(strstr(buf,"\nsetup=discovery\n"))return kTxtDiscovery;
        if(strstr(buf,"\nsetup=usb\n"))return kTxtUsbSetup;
        return kTxtStarting;
    }
    if(strstr(buf,"state=starting_decoder")||strstr(buf,"state=draining")) return kTxtStarting;
    if(strstr(buf,"state=replug_required")) return kTxtReplug;
    if(strstr(buf,"state=clock_invalid")) return kTxtClockInvalid;
    if(strstr(buf,"state=unsupported_device")) return kTxtUnsupported;
    if(strstr(buf,"state=several_devices")) return kTxtSeveral;
    if(strstr(buf,"state=waiting_for_hmi")) return phone?kTxtStarting:kTxtNoPhone;   // request just written
    if(strstr(buf,"state=waiting_for_phone")) return kTxtNoPhone;
    return kTxtConnectUsb;
}
class Entry;
// Android Auto uses one inert HMI state. BACK goes back in iDrive's history rather than climbing nested hold states.
const unsigned kHoldCount=1;
// Decides, shortly after a hold state lost focus, what happened:
//   another hold state has the focus (BACK climbed a level)         -> nothing
//   a hard key was pressed (flag from nbt_knob)                      -> hide
//   a hold state is still visible (popup)                           -> one re-hold (rate-limited), else wait
//   settings page focused                                          -> keep projection hidden
//   else (MENU, MEDIA, ... left the page)                           -> hide
class Checker : public bmw::Runnable {
public:
    Entry* e; bool pending;
    Checker():e(0),pending(false) {}
    void run();
};
// Safety net: 5 s after a re-hold attempt a hold state must have the focus; otherwise the picture is hidden, so turns
// and presses never drive an invisible iDrive page underneath.
class Verifier : public bmw::Runnable {
public:
    Entry* e; bool pending;
    Verifier():e(0),pending(false) {}
    void run();
};
struct HoldSlot { Entry* e; unsigned idx; };
// Returns to page 10 after a service restart.
class BackToEntry : public bmw::Runnable {
public:
    bmw::PluginApp* app;
    BackToEntry():app(0) {}
    // 53 first, then 700..709 (each focus event works only 11 times per HMI start, see kEvPoolFirst)
    void run() {
        if(!app)return;
        static unsigned uses=0;
        const unsigned ev=uses<10?kEvEntry:700+((uses-10)/10)%10;
        ++uses;
        plog("back to page 10, focus event",(int)ev);app->triggerEvent(ev);
    }
};
// Show request (2026-11-17, to replace favourite 8): a program creates /fs/ram3/nbt-aa-show; the poll below removes it
// and, while Android Auto runs, sends the hold focus event (52/54, through hold(): rate limit and loop guard apply) to
// bring the picture to the front from wherever iDrive is. Open: whether iDrive honours the focus event while another
// application is in front: car 2026-11-17, yes - brought to the front at once. The focus handlers start the poll.
const char* const kShowRequest="/fs/ram3/nbt-aa-show";
// Car data: CDS properties driving.gear and sensors.PDCStatus (names from NBT-AAD's EVO app), subscribed 3 s after
// the page is opened; every change goes to the plugin log and to /fs/ram3/nbt-aa-gear / nbt-aa-pdc. Car 2026-11-17: both exist on
// this NBT; '{"PDCStatus":1}' = parking assistant on screen, 2 = off; gear read '{"gear":15}' in P.
// Back after parking (user 2026-11-17: after the parking assistant iDrive returned to its last screen, not to Android
// Auto): when PDCStatus becomes 1 while the picture is on screen (no nbt-aa-hidden yet: the PDC value comes ~150 ms
// before the page loses focus), its end (2) creates the show request, so Android Auto comes back.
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
int g_lastPdc=-1;
bool onPdc(void*,const bmw::BasicString<unsigned short>& v){
    cdsLog("sensors.PDCStatus","/fs/ram3/nbt-aa-pdc",v);
    char text[160];cdsText(v,text,sizeof(text));
    const char* d=text;while(*d&&(*d<'0'||*d>'9'))++d;
    const int st=*d?atoi(d):-1;
    if((st!=1&&st!=2)||st==g_lastPdc)return true;
    g_lastPdc=st;
    if(st==1){g_pdcFromAa=access(kHidden,F_OK)!=0;plog("parking assistant on, Android Auto was on screen",g_pdcFromAa?1:0);}
    else if(st==2&&g_pdcFromAa){
        g_pdcFromAa=false;
        if(access(kLeave,F_OK)!=0){touch(kShowRequest);plog("parking assistant off: back to Android Auto",0);}
    }
    return true;
}
class CdsSubscribe : public bmw::Runnable {
public:
    bmw::PluginApp* app;
    bool scheduled, subscribed;
    CdsSubscribe():app(0),scheduled(false),subscribed(false) {}
    void start() { if(app&&!scheduled){scheduled=true;app->post(this,3000);} }
    void run() {
        if(!app||subscribed)return;
        bmw::BasicString<char> g("driving.gear"),p("sensors.PDCStatus"),d("controls.headlights");
        bmw::CdsDelegate dg={app,&onGear},dp={app,&onPdc},dd={app,&onHeadlights};
        app->cdsAddPropertyChangedEventHandler(g,0,dg);
        app->cdsAddPropertyChangedEventHandler(p,0,dp);
        app->cdsAddPropertyChangedEventHandler(d,0,dd);
        subscribed=true;
        plog("CDS handlers for driving.gear, sensors.PDCStatus and controls.headlights registered",0);
    }
    void detach() {
        bmw::PluginApp* previous=app;
        app=0;
        scheduled=false;
        if(!subscribed)return;
        subscribed=false;
        bmw::BasicString<char> g("driving.gear"),p("sensors.PDCStatus"),d("controls.headlights");
        previous->cdsRemovePropertyChangedEventHandler(g);
        previous->cdsRemovePropertyChangedEventHandler(p);
        previous->cdsRemovePropertyChangedEventHandler(d);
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
    bmw::PluginApp* app; Entry* e; bool active; int target;
    TargetPoll():app(0),e(0),active(false),target(10) {}
    void start() { if(!active&&app){active=true;app->post(this,0);} }
    void updateOpenTarget(bool running) {
        const int want=running?(int)(kHoldState+kHoldCount-1):(int)kEntryState;
        if(want!=target){app->updateModel(kTargetModel,want);target=want;plog("open button target ->",want);}
    }
    void run();
};
class Entry : public bmw::Runnable {
public:
    bmw::PluginApp* app;
    bool stopping, polling, entryFocused, running;
    unsigned focusMask, visibleMask, settingsMask;
    unsigned shownText; int shownBoot; long window; unsigned holds, ignoredHolds; long long lastPopupHoldMs, lastHoldMs, lastFocusMs, entrySinceMs;
    long lastGuardReset;
    Checker checker;
    Verifier verifier;
    BackToEntry back;
    TargetPoll target;
    HoldSlot slots[kHoldCount];
    Entry():app(0),stopping(false),polling(false),entryFocused(false),running(false),focusMask(0),visibleMask(0),settingsMask(0),
            shownText(0),shownBoot(-1),window(0),holds(0),ignoredHolds(0),lastPopupHoldMs(-100000),lastHoldMs(-100000),lastFocusMs(0),entrySinceMs(-100000),lastGuardReset(-1000),showUntilMs(0),showRetryAtMs(0),evIdx(kEvPoolCount-1),evUses(kEvPoolUses),evIgnoredSeen(0),exitPending(false),exitDeadlineMs(0),exitRetryMs(0),exitUses(0) {
        checker.e=this; verifier.e=this; target.e=this;
        for(unsigned i=0;i<kHoldCount;++i){slots[i].e=this;slots[i].idx=i;}
    }
    bool holdFocused() const { return focusMask!=0; }
    bool holdVisible() const { return visibleMask!=0; }
    bool settingsFocused() const { return entryFocused||settingsMask!=0; }
    void hideForSettings(bool recoverBack=false) {
        showUntilMs=0;showRetryAtMs=0;
        unlink(kShowRequest);
        if(!recoverBack){unlink(kBackKey);touch(kHidden);}
    }
    void settingsChildFocus(unsigned state,bool focused) {
        const unsigned mask=1u<<(state-kRestartState);
        if(focused){settingsMask|=mask;hideForSettings();}
        else settingsMask&=~mask;
    }
    void syncBootSetting() {
        bool enabled;
        if(readBootSetting(enabled)&&shownBoot!=enabled){
            app->updateModel(kBootModel,enabled);
            shownBoot=enabled;
        }
    }
    bool transientEntryAction() const {
        bool sessionRunning=false;
        readStatus(&sessionRunning);
        return sessionRunning&&now_ms()-entrySinceMs<1000;
    }
    void check(unsigned delay) { if(!checker.pending&&!stopping&&app){checker.pending=true;app->post(&checker,delay);} }
    void verify() { if(!verifier.pending&&!stopping&&app){verifier.pending=true;app->post(&verifier,5000);} }
    // counted=false: a show request and its one follow-up (NAV key, parking assistant, AUX): one per driver action, so
    // they do not use up the loop guard (car 2026-11-18: a few NAV presses -> "refused by loop guard" for a minute)
    void hold(const char* why,bool counted=true) {
        if(exitPending){plog("hold skipped: iDrive handoff pending");return;}
        const long long tm=now_ms();
        if(tm-lastHoldMs<1000){plog("hold skipped (one was just sent)");return;}
        lastHoldMs=tm;
        long t=now_s();
        if(t-window>=60){window=t;holds=0;}
        if(counted&&++holds>10){plog("hold refused by loop guard (10/min)");touch(kHidden);return;}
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
    // HMI thread, every 500 ms while our page has focus: status text and settings labels.
    void run() {
        if(stopping||!app){polling=false;return;}
        if(!entryFocused&&!holdFocused()){polling=false;return;}
        unsigned text=readStatus(&running);
        if(text!=shownText){bmw::TextID tx(text);app->updateModel(kStatusModel,tx);shownText=text;}
        if(entryFocused)syncBootSetting();
        app->post(this,500);
    }
    void startPolling(unsigned delay) { if(!polling&&!stopping){polling=true;app->post(this,delay);} }
    static bool entryFocus(void* self,const bmw::Parcel& p) {
        Entry* e=static_cast<Entry*>(self);
        bool focused=false;p.readBool(focused);
        const bool entered=focused&&!e->entryFocused;
        e->entryFocused=focused;e->lastFocusMs=now_ms();
        plog("entry focus",focused);
        if(focused)g_entrySeen=true;
        if(focused&&!e->stopping){
            e->target.start();
            g_cds.start();
            if(entered){
                e->entrySinceMs=now_ms();
                // Let the checker recover a controller input sent to projection, not stale focus retries.
                const bool back=!e->exitPending&&access(kLeave,F_OK)!=0&&access(kHidden,F_OK)!=0&&recentBack();
                e->hideForSettings(back);
                e->syncBootSetting();
            }
            if(!e->exitPending)unlink(kLeave);  // the driver came back on purpose
            touch(kRequest);
            if(readStatus(&e->running)==kTxtServiceDown)launchService();   // service not running: start it now
            e->target.updateOpenTarget(e->running);
            e->startPolling(50);
        }
        return true;
    }
    static bool bootToggle(void* self,const bmw::Parcel&) {
        Entry* e=static_cast<Entry*>(self);
        if(e->stopping||!e->entryFocused)return false;
        bool enabled;
        if(!readBootSetting(enabled))return false;
        int error=0;
        if(enabled){
            const int fd=open(kBootOff,O_WRONLY|O_CREAT|O_EXCL,0644);
            if(fd<0)error=errno;
            else if(close(fd)<0)error=errno;
        }else if(unlink(kBootOff)<0)error=errno;
        if(error)plog("cannot save first-session setting",error);
        else plog("show first session now",!enabled);
        e->shownBoot=-1;   // Reconcile the checkbox with the actual flag, including write failures.
        e->syncBootSetting();
        return error==0;
    }
    static bool restartFocus(void* self,const bmw::Parcel& p) {
        Entry* e=static_cast<Entry*>(self);
        bool focused=false;p.readBool(focused);
        plog("restart page focus",focused);
        if(e->stopping)return true;
        e->settingsChildFocus(kRestartState,focused);
        if(focused){
            if(e->transientEntryAction())plog("service restart ignored during entry transition");
            else{
                restartService();
                e->holds=0;e->window=now_s();e->lastPopupHoldMs=-100000;   // fresh loop guard for the new session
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
        const bool wasFocused=(e->focusMask&(1u<<s->idx))!=0;
        if(focused)e->focusMask|=1u<<s->idx; else e->focusMask&=~(1u<<s->idx);
        e->lastFocusMs=now_ms();
        plog(focused?"hold focus 1, level":"hold focus 0, level",(int)s->idx);
        if(focused){
            e->target.start();
            // Opening projection directly gives automatic focus recovery a fresh budget.
            if(!wasFocused&&now_ms()-e->lastHoldMs>3000&&e->holds&&now_s()-e->lastGuardReset>=60){
                plog("projection opened: loop guard reset",(int)e->holds);e->holds=0;e->window=now_s();e->lastGuardReset=now_s();}
            if(!e->exitPending){unlink(kLeave);unlink(kHidden);touch(kRequest);e->ignoredHolds=0;e->startPolling(500);}
        }else if(wasFocused)e->check(150); // decide after the HMI has finished its transition
        return true;
    }
    static bool holdVisibility(void* self,const bmw::Parcel& p) {
        HoldSlot* s=static_cast<HoldSlot*>(self); Entry* e=s->e;
        bool visible=false;p.readBool(visible);
        if(visible)e->visibleMask|=1u<<s->idx; else e->visibleMask&=~(1u<<s->idx);
        return true;
    }
};
void TargetPoll::run() {
    if(!app||!e||e->stopping){active=false;return;}
    bool running=false;
    readStatus(&running);
    updateOpenTarget(running);
    long long exitDeadline=0;
    if(takeExitRequest(&exitDeadline)){
        if(!running||access(kHidden,F_OK)==0)plog("exit to iDrive ignored: projection not visible",0);
        else if(!e->exitPending){
            int fd=open(kLeave,O_WRONLY|O_CREAT|O_TRUNC,0644);
            if(fd<0)plog("exit to iDrive: cannot write leave flag",errno);
            else{
                close(fd);
                unlink(kShowRequest);unlink(kBackKey);
                e->showUntilMs=0;e->showRetryAtMs=0;g_pdcFromAa=false;
                const long long tm=now_ms();
                e->exitPending=true;e->exitRetryMs=tm+1100;
                e->exitDeadlineMs=exitDeadline-500<tm+3000?exitDeadline-500:tm+3000;
                e->exitHome();
                if(!e->holdFocused())e->check(150);
            }
        }
    }
    const bool showRequested=unlink(kShowRequest)==0;
    if(showRequested&&e->settingsFocused())plog("show request ignored: settings open");
    else if(showRequested){
        // NAV (car 2026-11-18): iDrive opens its navigation ~1.3 s after the key, after the show request has already
        // brought Android Auto back, and so took the screen again; with Android Auto already on screen (NAV pressed in
        // Android Auto) it always did. For 4 s the Checker takes the focus back once more.
        if(e->exitPending){e->exitPending=false;unlink(kLeave);plog("exit to iDrive cancelled by show request",0);}
        if(running)e->showUntilMs=now_ms()+4000;
        unlink(kLeave);                    // an iDrive key from before this request (written also while hidden)
        if(!running)plog("show request ignored: Android Auto not running",0);
        else if(e->holdFocused())plog("show request: already on screen",0);
        else e->showHold("show request");
    }
    if(e->exitPending&&now_ms()>=e->exitDeadlineMs){
        e->exitPending=false;unlink(kLeave);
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
    if(e->exitPending||unlink(kLeave)==0){unlink(kLeave);e->exitPending=false;plog("check: leave iDrive page");g_pdcFromAa=false;touch(kHidden);e->showUntilMs=0;e->showRetryAtMs=0;return;}
    {
        const bool back=recentBack();
        unlink(kBackKey);
        if(back&&e->running){
            const long long wait=1000-(now_ms()-e->lastHoldMs);
            if(wait>0){touch(kBackKey);e->check((unsigned)wait+50);plog("check: BACK left the page, hold in ms",(int)wait);return;}
            plog("check: BACK left the page -> back to Android Auto");e->hold("hold (after BACK)");return;
        }
        if(e->settingsFocused()){touch(kHidden);return;}
    }
    if(e->running&&now_ms()<e->showUntilMs){
        const long long wait=1000-(now_ms()-e->lastHoldMs);       // hold() sends at most one event per second
        if(wait>0){e->check((unsigned)wait+50);plog("check: focus taken after a show request, hold in ms",(int)wait);return;}
        e->showUntilMs=0;
        e->showHold("check: focus taken after a show request (NAV: iDrive navigation) -> hold");
        return;
    }
    if(e->running&&e->holdVisible()){
        long long tm=now_ms();
        if(tm-e->lastPopupHoldMs>=1500){e->lastPopupHoldMs=tm;e->hold("check: popup -> hold");}
        else plog("check: popup, waiting");
        return;
    }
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
enum { kTxtSysRestarting=24, kTxtSysTooEarly=25, kTxtSysRunning=26, kTxtSysOpenAgain=27, kTxtSysNoGateway=28,
       kTxtSysRefused=29, kTxtSysNoAnswer=30, kTxtSysHelperFailed=32 };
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
        if(n==0&&mono_s()-started<20){active=true;g_sysApp->post(this,500);return;}
        int rc=-1;
        if(n>0&&n<(ssize_t)sizeof(buf)-1){
            if(buf[n-1]=='\n')--n;
            ssize_t digits=0;
            while(digits<n&&buf[digits]>='0'&&buf[digits]<='9')++digits;
            if(n>0&&digits==n){buf[n]=0;rc=atoi(buf);}
        }
        if(rc==0){plog("system restart: reset accepted",0);return;}     // the head unit restarts: "Restarting ..." stays
        plog("system restart failed, nbt_reset exit",rc);
        sysShow(rc==1?kTxtSysNoGateway:rc==2?kTxtSysRefused:rc==3?kTxtSysNoAnswer:kTxtSysHelperFailed);
        g_sysLastRun=-100000;                                          // failed: a new attempt is allowed at once
    }
};
SysPoll g_sysPoll;

bool sysAskFocus(void* self,const bmw::Parcel& p) {
    Entry* e=static_cast<Entry*>(self);
    bool focused=false;p.readBool(focused);
    if(e->stopping)return true;
    e->settingsChildFocus(kSysAskState,focused);
    if(focused){g_sysAsk=mono_s();plog("system restart page focus",1);}
    return true;
}
bool sysGoFocus(void* self,const bmw::Parcel& p) {
    Entry* e=static_cast<Entry*>(self);
    bool focused=false;p.readBool(focused);
    if(e->stopping)return true;
    e->settingsChildFocus(kSysGoState,focused);
    if(!focused)return true;
    const long t=mono_s();
    if(t<kSysBootGuard){plog("system restart ignored: less than 30 s after boot",0);sysShow(kTxtSysTooEarly);return true;}
    if(t-g_sysAsk>kSysAskWindow){plog("system restart ignored: page 33 not opened just before",0);sysShow(kTxtSysOpenAgain);return true;}
    if(t-g_sysLastRun<kSysRepeatGuard){plog("system restart ignored: already started",0);sysShow(kTxtSysRunning);return true;}
    g_sysLastRun=t;
    plog("system restart requested, running nbt_reset",0);
    sysShow(kTxtSysRestarting);
    unlink(kSysRc);
    if(!sysRunReset()){plog("system restart: could not start nbt_reset",0);sysShow(kTxtSysHelperFailed);g_sysLastRun=-100000;return true;}
    g_sysPoll.start();
    return true;
}

Entry entry;
bool created=false;
const char* const kFactoryPending="/var/opt/hmi/data/rw/NbtAndroidAutoRT/plugin-init.pending";
bool armFactoryGuard() {
    int fd=open(kFactoryPending,O_WRONLY|O_CREAT|O_EXCL,0600);
    if(fd<0){
        int error=errno;
        plog(error==EEXIST?"plugin initialization quarantined":"cannot arm plugin initialization guard",error);
        return false;
    }
    int error=fsync(fd)<0?errno:0;
    if(close(fd)<0&&!error)error=errno;
    if(error)plog("cannot sync plugin initialization guard",error);
    return error==0;
}
bmw::IPluginApp* create(bmw::IDispatcher& d,const char* name,const bmw::Bundle& p,const bmw::Bundle& c) {
    if(created||!armFactoryGuard())return 0;
    bmw::PluginApp* app=new bmw::PluginApp(d,bmw::BasicString<char>(name),p,c);
    entry.app=app;entry.stopping=false;entry.polling=false;entry.checker.e=&entry;entry.checker.pending=false;entry.verifier.e=&entry;entry.verifier.pending=false;
    entry.focusMask=entry.visibleMask=entry.settingsMask=0;entry.entryFocused=false;g_entrySeen=false;
    bmw::ActionDelegate onEntry={&entry,&Entry::entryFocus};
    app->addHandler(kEntryState,kFocus,onEntry);
    entry.back.app=app;
    entry.target.app=app;entry.target.e=&entry;entry.target.active=false;entry.target.target=kEntryState;
    bmw::ActionDelegate onRestart={&entry,&Entry::restartFocus};
    app->addHandler(kRestartState,kFocus,onRestart);
    bmw::ActionDelegate onBoot={&entry,&Entry::bootToggle};
    app->addHandler(kBootAction,onBoot);
    entry.shownBoot=-1;
    for(unsigned i=0;i<kHoldCount;++i){
        bmw::ActionDelegate onHold={&entry.slots[i],&Entry::holdFocus};
        bmw::ActionDelegate onHoldVisible={&entry.slots[i],&Entry::holdVisibility};
        app->addHandler(kHoldState+i,kFocus,onHold);
        app->addHandler(kHoldState+i,kVisible,onHoldVisible);  // type 11 = VISIBLE, as BMW's ActiveSeating registers it
    }
    g_sysApp=app;
    bmw::ActionDelegate onSysAsk={&entry,&sysAskFocus};
    bmw::ActionDelegate onSysGo={&entry,&sysGoFocus};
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
    unlink(kExitToIdrive);
    g_cds.app=app;g_cds.scheduled=false;
    if(unlink(kFactoryPending)<0)plog("cannot clear plugin initialization guard",errno);
    return reinterpret_cast<bmw::IPluginApp*>(app);
}
void destroy(bmw::IPluginApp* p) {
    if(!created||entry.stopping||p!=reinterpret_cast<bmw::IPluginApp*>(entry.app))return;
    entry.stopping=true;
    touch(kHidden);
    entry.checker.e=0;entry.verifier.e=0;entry.back.app=0;entry.target.app=0;entry.target.e=0;
    entry.target.active=false;g_sysApp=0;g_sysPoll.active=false;
    g_pdcFromAa=false;g_lastPdc=-1;
    g_cds.detach();
    bmw::PluginApp* app=entry.app;
    entry.app=0;
    app->stop();
    delete app;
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
