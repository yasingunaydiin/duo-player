#include "host.h"
#include <SDL.h>
#include <cstdio>
#include <cstdlib>
#include <switch.h>
#include <sys/stat.h>

// --- Memory for generated code ---
// The emulator translates DS code to Switch code while the game runs. The system doesn't allow
// memory that is both writable and executable, so the same memory is mapped at two addresses.
extern "C" { uint8_t *DuoJitWrite = nullptr, *DuoJitRun = nullptr; }
static constexpr size_t JIT_SIZE = 32 << 20; // ARMJIT_Global::CodeMemorySliceSize
static void* jitMemory = nullptr;
static VirtmemReservation *runReserved = nullptr, *writeReserved = nullptr;
static bool jitMapped = false;
static std::string problem;

static bool jitInit() {
    Handle self = envGetOwnProcessHandle();
    if (self == INVALID_HANDLE || !envIsSyscallHinted(0x73) || !envIsSyscallHinted(0x74) || !envIsSyscallHinted(0x75) ||
        !envIsSyscallHinted(0x77) || !envIsSyscallHinted(0x78)) {
        problem = "Homebrew has no permission to run generated code here.";
        return false;
    }
    jitMemory = aligned_alloc(0x1000, JIT_SIZE);
    if (!jitMemory) { problem = "There isn't enough free memory."; return false; }
    virtmemLock();
    void* run = virtmemFindCodeMemory(JIT_SIZE, 0x1000);
    if (run) runReserved = virtmemAddReservation(run, JIT_SIZE);
    void* write = virtmemFindAslr(JIT_SIZE, 0x1000);
    if (write) writeReserved = virtmemAddReservation(write, JIT_SIZE);
    virtmemUnlock();
    Result r = run && write ? 0 : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    if (R_SUCCEEDED(r)) {
        r = svcMapProcessCodeMemory(self, (u64)run, (u64)jitMemory, JIT_SIZE);
        jitMapped = R_SUCCEEDED(r);
    }
    if (R_SUCCEEDED(r)) r = svcSetProcessMemoryPermission(self, (u64)run, JIT_SIZE, Perm_Rx);
    if (R_SUCCEEDED(r)) r = svcMapProcessMemory(write, self, (u64)run, JIT_SIZE);
    DuoJitRun = (uint8_t*)run;
    if (R_FAILED(r)) {
        char s[64];
        snprintf(s, sizeof s, "Code memory error 0x%x.", r);
        problem = s;
        return false;
    }
    DuoJitWrite = (uint8_t*)write;
    return true;
}

// The Homebrew Menu gets this memory back, so everything has to be undone.
static void jitExit() {
    Handle self = envGetOwnProcessHandle();
    if (DuoJitWrite) svcUnmapProcessMemory(DuoJitWrite, self, (u64)DuoJitRun, JIT_SIZE);
    if (jitMapped) svcUnmapProcessCodeMemory(self, (u64)DuoJitRun, (u64)jitMemory, JIT_SIZE);
    virtmemLock();
    if (runReserved) virtmemRemoveReservation(runReserved);
    if (writeReserved) virtmemRemoveReservation(writeReserved);
    virtmemUnlock();
    free(jitMemory);
}

// --- App ---
static PadState pads;
static void clockInit();
static void clockExit();

bool hostInit() {
    appletLockExit(); // closing the app waits for hostExit, so saves get written
    mkdir("/switch", 0777);
    mkdir("/switch/duo", 0777);
    freopen("/switch/duo/log.txt", "w", stderr);
    setvbuf(stderr, nullptr, _IONBF, 0);
    if (R_FAILED(romfsInit())) fprintf(stderr, "Couldn't open the built-in files\n");
    // On the Switch a thread only makes way for more urgent ones: drawing the screen must not hold up the sound.
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2D);
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pads);
    hidInitializeTouchScreen();
    clockInit();
    bool ok = jitInit();
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    fprintf(stderr, "Duo: applet type %d, memory %llu/%llu MB, code memory %s\n", (int)appletGetAppletType(),
            (unsigned long long)used >> 20, (unsigned long long)total >> 20, ok ? "ok" : problem.c_str());
    return ok;
}
void hostExit() {
    clockExit();
    jitExit();
    romfsExit();
    fclose(stderr);
    appletUnlockExit();
}
const char* hostProblem() { return problem.c_str(); }
bool hostLowMemory() {
    AppletType t = appletGetAppletType();
    return t != AppletType_Application && t != AppletType_SystemApplication;
}
std::string hostFolder() { return "/switch/duo"; }
std::string hostAssets() { return "romfs:/"; }

tm localTime(time_t t) {
    TimeCalendarTime c{};
    TimeCalendarAdditionalInfo info{};
    if (R_FAILED(timeToCalendarTimeWithMyRule((u64)t, &c, &info))) return *gmtime(&t);
    tm r{};
    r.tm_year = c.year - 1900;
    r.tm_mon = c.month - 1;
    r.tm_mday = c.day;
    r.tm_hour = c.hour;
    r.tm_min = c.minute;
    r.tm_sec = c.second;
    r.tm_wday = info.wday;
    r.tm_yday = info.yday;
    return r;
}

// --- Threads ---
struct HostThread {
    Thread t{};
    std::function<void()> fn;
    bool running = false;
};
HostThread* threadStart(std::function<void()> fn, Core core) {
    auto* h = new HostThread;
    h->fn = std::move(fn);
    u64 allowed = 0;
    svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    int cpu = allowed >> core & 1 ? (int)core : -2; // -2: the default core
    Result r = threadCreate(&h->t, [](void* p) { ((HostThread*)p)->fn(); }, h, nullptr, 1 << 20, 0x2C, cpu);
    if (R_SUCCEEDED(r)) {
        r = threadStart(&h->t);
        if (R_FAILED(r)) threadClose(&h->t);
    }
    if (R_FAILED(r)) {
        fprintf(stderr, "Couldn't start a thread: 0x%x\n", r);
        delete h;
        return nullptr;
    }
    h->running = true;
    return h;
}
void threadJoin(HostThread* h) {
    if (!h || !h->running) return;
    threadWaitForExit(&h->t);
    threadClose(&h->t);
    h->running = false;
}
void threadFree(HostThread* h) { threadJoin(h); delete h; }

// --- Controllers ---
void padPoll() { padUpdate(&pads); }
bool padButton(int b) {
    u64 held = padGetButtons(&pads), want = 0;
    switch (b) {
    case SDL_CONTROLLER_BUTTON_B: want = HidNpadButton_A; break; // the right-hand button
    case SDL_CONTROLLER_BUTTON_A: want = HidNpadButton_B; break;
    case SDL_CONTROLLER_BUTTON_Y: want = HidNpadButton_X; break;
    case SDL_CONTROLLER_BUTTON_X: want = HidNpadButton_Y; break;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: want = HidNpadButton_L; break;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: want = HidNpadButton_R; break;
    case SDL_CONTROLLER_BUTTON_START: want = HidNpadButton_Plus; break;
    case SDL_CONTROLLER_BUTTON_BACK: want = HidNpadButton_Minus; break;
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: want = HidNpadButton_StickR; break;
    case SDL_CONTROLLER_BUTTON_DPAD_UP: want = HidNpadButton_Up; break;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: want = HidNpadButton_Down; break;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: want = HidNpadButton_Left; break;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: want = HidNpadButton_Right; break;
    }
    return held & want;
}
int padAxis(int a) {
    HidAnalogStickState s = padGetStickPos(&pads, 0);
    u64 held = padGetButtons(&pads);
    switch (a) {
    case SDL_CONTROLLER_AXIS_LEFTX: return s.x;
    case SDL_CONTROLLER_AXIS_LEFTY: return -s.y; // SDL: down is positive
    case SDL_CONTROLLER_AXIS_TRIGGERLEFT: return held & HidNpadButton_ZL ? 32767 : 0;
    case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: return held & HidNpadButton_ZR ? 32767 : 0;
    }
    return 0;
}
bool hostDocked() { return appletGetOperationMode() == AppletOperationMode_Console; }
bool hostTouch(float& x, float& y) {
    HidTouchScreenState t{};
    if (!hidGetTouchScreenStates(&t, 1) || t.count < 1) return false;
    x = t.touches[0].x;
    y = t.touches[0].y;
    return true;
}

// --- Processor speed ---
// 1785 MHz is the speed Nintendo's own boost mode uses; normally it's 1020. Docking or sleep
// resets it, so it's checked every second.
static constexpr u32 FAST = 1785000000;
static bool clockOpen = false, clockNew = false;
static ClkrstSession cpu;
static u32 normalClock = 0;

static Result clockGet(u32* hz) { return clockNew ? clkrstGetClockRate(&cpu, hz) : pcvGetClockRate(PcvModule_CpuBus, hz); }
static Result clockSet(u32 hz) { return clockNew ? clkrstSetClockRate(&cpu, hz) : pcvSetClockRate(PcvModule_CpuBus, hz); }

int hostClock() {
    u32 hz = 0;
    return clockOpen && R_SUCCEEDED(clockGet(&hz)) ? hz / 1000000 : 0;
}

static void clockInit() {
    clockNew = hosversionAtLeast(8, 0, 0);
    Result r = clockNew ? clkrstInitialize() : pcvInitialize();
    if (R_SUCCEEDED(r) && clockNew) {
        r = clkrstOpenSession(&cpu, PcvModuleId_CpuBus, 3);
        if (R_FAILED(r)) clkrstExit();
    }
    clockOpen = R_SUCCEEDED(r);
    if (!clockOpen) fprintf(stderr, "Can't change the processor speed: 0x%x\n", r);
}
void hostBoost(bool on) {
    static bool boosted = false;
    static u64 checked = 0;
    u64 now = armTicksToNs(armGetSystemTick()) / 1000000;
    if (!clockOpen || (on == boosted && (!on || now - checked < 1000))) return;
    checked = now;
    u32 hz = 0;
    if (on) {
        if (R_FAILED(clockGet(&hz))) return;
        if (!boosted) normalClock = hz;
        Result r = hz < FAST ? clockSet(FAST) : 0;
        if (!boosted) {
            u32 got = 0;
            clockGet(&got);
            fprintf(stderr, "Processor: %u -> %u MHz (0x%x)\n", hz / 1000000, got / 1000000, r);
        }
    } else if (normalClock) clockSet(normalClock);
    boosted = on;
}
static void clockExit() {
    if (!clockOpen) return;
    hostBoost(false);
    if (clockNew) { clkrstCloseSession(&cpu); clkrstExit(); }
    else pcvExit();
}

// --- The user's profile ---
bool hostUser(std::string& name, std::vector<unsigned char>& picture) {
    if (R_FAILED(accountInitialize(AccountServiceType_Application))) return false;
    // Whoever was picked when the app was opened, else the only user, else the last one active.
    AccountUid uid{};
    if (R_FAILED(accountGetPreselectedUser(&uid)) || !accountUidIsValid(&uid))
        if (R_FAILED(accountTrySelectUserWithoutInteraction(&uid, false)) || !accountUidIsValid(&uid))
            if (R_FAILED(accountGetLastOpenedUser(&uid)) || !accountUidIsValid(&uid)) {
                s32 n = 0;
                if (R_FAILED(accountListAllUsers(&uid, 1, &n)) || n < 1) uid = {};
            }
    AccountProfile profile;
    Result r = accountUidIsValid(&uid) ? accountGetProfile(&profile, uid) : 1;
    if (R_SUCCEEDED(r)) {
        AccountProfileBase base{};
        if (R_SUCCEEDED(accountProfileGet(&profile, nullptr, &base))) name.assign(base.nickname, strnlen(base.nickname, sizeof base.nickname));
        u32 size = 0;
        r = accountProfileGetImageSize(&profile, &size);
        if (R_SUCCEEDED(r)) {
            picture.resize(size);
            r = accountProfileLoadImage(&profile, picture.data(), size, &size);
            picture.resize(R_SUCCEEDED(r) ? size : 0);
        }
        accountProfileClose(&profile);
    }
    accountExit();
    if (R_FAILED(r)) fprintf(stderr, "Couldn't read the user's profile: 0x%x\n", r);
    return !name.empty() || !picture.empty();
}
