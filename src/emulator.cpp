#include "emulator.h"
#include "host.h"
#include "sound.h"
#include "library.h"

#include <SDL.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>

#include "Args.h"
#include "CRC32.h"
#include "MemConstants.h"
#include "GPU.h"
#include "NDS.h"
#include "NDSCart.h"
#include "RTC.h"
#include "SPU.h"
#include "Savestate.h"

using namespace melonDS;
namespace melonDS { extern bool DuoSkipDrawing, DuoSkipNext, DuoDrewFrame; extern u64 DuoWait3D; void DuoFinish3D(); } // from switch/melonDS.patch

static constexpr int RATE = SOUND_RATE;
static constexpr double DS_FPS = 33513982.0 / (560190.0); // 59.826 Hz

static bool readFile(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    out.resize(n > 0 ? n : 0);
    bool ok = n >= 0 && fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok;
}

// melonDS's free BIOS has an empty stub for BIOS call 0x13, Huffman decompression, so
// games using it show garbage. This puts a working routine in the BIOS's unused space
// and points the stub at it. If the BIOS isn't laid out as expected, nothing changes.
template <size_t N>
static void addHuffman(std::array<u8, N>& bios, u32 at) {
    static const u32 code[] = {
#include "bios_huffman.inc"
    };
    constexpr u32 count = sizeof code / 4;
    auto get = [&](u32 o) { u32 v; memcpy(&v, &bios[o], 4); return v; };
    auto put = [&](u32 o, u32 v) { memcpy(&bios[o], &v, 4); };
    auto branch = [](u32 from, u32 to) { return 0xEA000000 | (((to - from - 8) >> 2) & 0xFFFFFF); };

    for (u32 o = at; o < at + (count + 1) * 4; o += 4)
        if (get(o)) return; // not free space
    for (u32 o = 0; o + 8 + 0x20 * 4 <= at; o += 4) {
        if (get(o) != 0xE79FF10C || get(o + 4) != 0xE1A00000) continue; // the call dispatcher
        u32 stub = get(o + 8 + 0x13 * 4) & 0xFFFF;
        if (stub % 4 || stub + 4 > at || get(stub) >> 24 != 0xEA) return;
        u32 exit = stub + 8 + (u32)((s32)(get(stub) << 8) >> 6);
        if (exit >= at) return;
        for (u32 i = 0; i < count; i++) put(at + i * 4, code[i]);
        put(at + count * 4, branch(at + count * 4, exit));
        put(stub, branch(stub, at));
        return;
    }
}

// The Switch's SD card can't rename over an existing file, so there the old one steps aside first.
// If that's interrupted, the old file is still there under this name.
static std::string asideName(const std::string& path) { return path + ".bak"; }
static void recoverFile(const std::string& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && std::filesystem::exists(asideName(path), ec))
        std::filesystem::rename(asideName(path), path, ec);
}
static bool replaceFile(const std::string& tmp, const std::string& path) {
    namespace fs = std::filesystem;
    static const bool aside = ON_SWITCH || getenv("DUO_RENAME_ASIDE"); // the variable is for testing
    std::error_code ec;
    if (aside && fs::exists(path, ec)) {
        fs::remove(asideName(path), ec);
        fs::rename(path, asideName(path), ec);
        if (ec) return false;
        fs::rename(tmp, path, ec);
        if (ec) { recoverFile(path); return false; }
        fs::remove(asideName(path), ec);
        return true;
    }
    fs::rename(tmp, path, ec);
    return !ec;
}

// Writes to a temporary file first, so a failure never damages the existing one.
static bool writeFile(const std::string& path, std::initializer_list<std::pair<const void*, size_t>> parts) {
    std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    bool ok = f;
    for (auto& p : parts) ok = ok && fwrite(p.first, 1, p.second, f) == p.second;
    if (f && fclose(f)) ok = false;
    if (ok && replaceFile(tmp, path)) return true;
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
    fprintf(stderr, "Couldn't write %s\n", path.c_str());
    return false;
}

// A save state file: this header, the picture, then melonDS's own savestate.
struct SlotHeader {
    char magic[4];
    uint32_t version, romId, size;
    int64_t when;
};
static constexpr size_t PICTURE = Emulator::W * Emulator::H * 2;

static bool readSlotHeader(FILE* f, SlotHeader& h, std::vector<uint32_t>& picture) {
    picture.resize(PICTURE);
    return fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "DUOS", 4) && h.version == 1 &&
           fread(picture.data(), 4, PICTURE, f) == PICTURE;
}

bool Emulator::readSlot(const std::string& path, int64_t& when, std::vector<uint32_t>& picture) {
    recoverFile(path);
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    SlotHeader h;
    bool ok = readSlotHeader(f, h, picture);
    fclose(f);
    when = ok ? h.when : 0;
    return ok;
}

bool Emulator::execute(Command c, const std::string& path) {
    if (done || !thread) return false;
    commandPath = path;
    commandOk = false;
    command = c;
    while (command != NONE && !done) SDL_Delay(1);
    return commandOk;
}

Emulator::Emulator() : frame(W * H * 2) {}
Emulator::~Emulator() { stop(); }

const char* systemFileName(int which) {
    static const char* names[] = {"bios9.bin", "bios7.bin", "firmware.bin"};
    return names[which];
}

static int fileOfSize(uintmax_t size) {
    // Firmware: 128 KB from a DSi/3DS (can't show the DS menu), 256 KB DS, 512 KB iQue DS.
    return size == ARM9BIOSSize ? BIOS9 : size == ARM7BIOSSize ? BIOS7 :
           size == 0x20000 || size == 0x40000 || size == 0x80000 ? FIRMWARE : -1;
}

int identifySystemFile(const std::string& path) {
    std::error_code ec;
    uintmax_t size = std::filesystem::file_size(path, ec);
    return ec ? -1 : fileOfSize(size);
}

FileState checkSystemFile(const std::string& dir, int which) {
    std::string path = dir + "/" + systemFileName(which);
    recoverFile(path);
    if (!std::filesystem::exists(path)) return FileState::Missing;
    if (identifySystemFile(path) != which) return FileState::Wrong;
    if (which == FIRMWARE) return FileState::Good;
    std::vector<uint8_t> d;
    if (!readFile(path, d)) return FileState::Wrong;
    u32 known = which == BIOS9 ? ARM9BIOSCRC32 : ARM7BIOSCRC32;
    return CRC32(d.data(), (int)d.size()) == known ? FileState::Good : FileState::Unverified;
}

bool Emulator::start(const std::string& path, const BootOptions& options, std::string& error) {
    stop();
    boot = options;
    for (int i = 0; i < SYSTEM_FILES; i++) {
        systemFiles[i].clear();
        if (!boot.useFiles) continue;
        std::string name = systemFileName(i);
        if (!readFile(boot.systemDir + "/" + name, systemFiles[i])) {
            error = name + " is missing or can't be read.";
            return false;
        }
        if (fileOfSize(systemFiles[i].size()) != i) {
            error = name + " isn't a valid DS file.";
            return false;
        }
    }
    if (*hostProblem()) {
        error = std::string(hostProblem()) + "\nHold R while opening a game to start the Homebrew Menu.";
        return false;
    }
    // Loaded straight into the memory the core will use: games are up to 512 MB.
    std::error_code ec;
    uintmax_t size = std::filesystem::file_size(path, ec);
    FILE* f = ec || size < 0x200 || size > 512u << 20 ? nullptr : fopen(path.c_str(), "rb");
    rom.reset(f ? new (std::nothrow) uint8_t[size] : nullptr);
    romSize = (uint32_t)size;
    bool loaded = rom && fread(rom.get(), 1, size, f) == size;
    if (f) fclose(f);
    if (!loaded) {
        error = f && !rom ? std::string("There isn't enough memory for this game.") +
                                (hostLowMemory() ? "\nClose Duo, then hold R while opening any Switch game." : "") : "The game file couldn't be read.";
        rom.reset();
        return false;
    }
    romId = 2166136261u ^ romSize; // ties save states to this exact game
    for (int i = 0; i < 0x200; i++) romId = (romId ^ rom[i]) * 16777619u;
    if (boot.useFiles) romId = ~romId; // a snapshot can't move between BIOSes
    command = NONE;
    savePath = withExtension(path, ".sav");
    sram.clear();
    recoverFile(savePath);
    if (std::filesystem::exists(savePath) && !readFile(savePath, sram)) {
        // Starting anyway would overwrite a save we failed to load.
        error = "The save file couldn't be read.";
        return false;
    }
    quit = paused = done = false;
    keyState = touchState = 0;
    frameCount = 0;
    saveDirty = firmwareDirty = fresh = false;
    thread = threadStart([this] { run(); }, CORE_GAME);
    if (!thread) error = "The game couldn't be started.";
    return thread;
}

void Emulator::stop() {
    quit = true;
    if (thread) threadFree(thread);
    thread = nullptr;
}

void Emulator::setPaused(bool p) { paused = p; }

void Emulator::setInput(uint32_t keys, bool touching, int x, int y) {
    keyState = keys;
    touchState = touching ? 1u << 31 | (uint32_t)x << 8 | (uint32_t)y : 0;
}

bool Emulator::takeFrame(uint32_t* top, uint32_t* bottom) {
    std::lock_guard<std::mutex> l(frameLock);
    if (!fresh) return false;
    memcpy(top, frame.data(), W * H * 4);
    memcpy(bottom, frame.data() + W * H, W * H * 4);
    fresh = false;
    return true;
}

// Games write saves in many small chunks, so wait for a quiet moment to write the file.
void Emulator::onSave(const uint8_t* data, uint32_t len) {
    sram.assign(data, data + len);
    saveDirty = true;
    saveTouched = SDL_GetTicks();
}

// Games and the DS menu can change settings stored in the firmware, such as the user name.
void Emulator::onFirmware(const uint8_t* data, uint32_t len) {
    if (!boot.useFiles) return;
    systemFiles[FIRMWARE].assign(data, data + len);
    firmwareDirty = true;
    saveTouched = SDL_GetTicks();
}

void Emulator::flushSave() {
    if (firmwareDirty) {
        namespace fs = std::filesystem;
        fs::path path = fs::path(boot.systemDir) / systemFileName(FIRMWARE), original = path;
        original.replace_filename("firmware.original.bin");
        std::error_code ec;
        if (!fs::exists(original)) fs::copy_file(path, original, ec); // keep the untouched dump
        if (!ec) writeFile(path.string(), {{systemFiles[FIRMWARE].data(), systemFiles[FIRMWARE].size()}});
        firmwareDirty = false;
    }
    if (!saveDirty) return;
    saveTouched = SDL_GetTicks(); // on failure, retry after another quiet period
    if (writeFile(savePath, {{sram.data(), sram.size()}})) saveDirty = false;
}

void Emulator::run() {
    // The core is created here because JIT memory permissions are per thread on macOS.
    NDSArgs args;
    if (boot.useFiles) {
        memcpy(args.ARM9BIOS->data(), systemFiles[BIOS9].data(), args.ARM9BIOS->size());
        memcpy(args.ARM7BIOS->data(), systemFiles[BIOS7].data(), args.ARM7BIOS->size());
        args.Firmware = Firmware(systemFiles[FIRMWARE].data(), (u32)systemFiles[FIRMWARE].size());
    } else {
        addHuffman(*args.ARM9BIOS, 0x800);
        addHuffman(*args.ARM7BIOS, 0x3000);
    }
    args.OutputSampleRate = RATE;
    args.Interpolation = AudioInterpolation::Linear;
    if (getenv("DUO_NO_JIT")) args.JIT = std::nullopt; // slow but simpler, for debugging
    auto nds = std::make_unique<NDS>(std::move(args), this);

    RendererSettings video{};
    video.ScaleFactor = 1;
    video.Threaded = !getenv("DUO_NO_THREADS"); // switch off for debugging
    nds->GetRenderer().SetRenderSettings(video);

    NDSCart::NDSCartArgs cartArgs;
    if (!sram.empty()) {
        cartArgs.SRAM = std::make_unique<u8[]>(sram.size());
        memcpy(cartArgs.SRAM.get(), sram.data(), sram.size());
        cartArgs.SRAMLength = (u32)sram.size();
    }
    auto cart = NDSCart::ParseROM(std::move(rom), romSize, this, std::move(cartArgs));
    if (!cart) { done = true; return; }

    nds->Reset();
    nds->SetNDSCart(std::move(cart));
    auto setClock = [&] {
        tm t = localTime(time(nullptr));
        nds->RTC.SetDateTime(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    };
    auto powerOn = [&] {
        nds->Reset();
        if (boot.direct || nds->NeedsDirectBoot()) nds->SetupDirectBoot(std::filesystem::path(savePath).stem().string() + ".nds");
        setClock();
        nds->Start();
    };
    powerOn();

    gameSoundClear();
    const bool audio = soundOpen();

    // Audio sets the pace: keep about 50 ms queued (80 on the slower Switch). The clock is a fallback in case
    // there's no audio device or it stops draining.
    const uint32_t target = RATE * (ON_SWITCH ? 80 : 50) / 1000 * 4;
    const double freq = (double)SDL_GetPerformanceFrequency();
    double next = SDL_GetPerformanceCounter() / freq;
    std::vector<s16> pcm(4096 * 2);

    auto saveSlot = [&] {
        Savestate state;
        if (state.Error || !nds->DoSavestate(&state) || state.Error) return false;
        SlotHeader h{{'D', 'U', 'O', 'S'}, 1, romId, state.Length(), (int64_t)time(nullptr)};
        std::vector<uint32_t> picture;
        {
            std::lock_guard<std::mutex> l(frameLock);
            picture = frame;
        }
        return writeFile(commandPath, {{&h, sizeof h}, {picture.data(), PICTURE * 4}, {state.Buffer(), h.size}});
    };
    auto loadSlot = [&] {
        FILE* f = fopen(commandPath.c_str(), "rb");
        if (!f) return false;
        SlotHeader h;
        std::vector<uint32_t> picture;
        std::vector<u8> data;
        bool ok = readSlotHeader(f, h, picture) && h.romId == romId && h.size <= 256u << 20;
        if (ok) {
            data.resize(h.size);
            ok = fread(data.data(), 1, h.size, f) == h.size;
        }
        fclose(f);
        Savestate backup;
        if (!ok || backup.Error || !nds->DoSavestate(&backup) || backup.Error) return false;
        Savestate state(data.data(), h.size, false);
        if (state.Error || !nds->DoSavestate(&state) || state.Error) {
            Savestate undo(backup.Buffer(), backup.Length(), false); // a half-loaded game would crash
            nds->DoSavestate(&undo);
            return false;
        }
        setClock();
        gameSoundClear();
        std::lock_guard<std::mutex> l(frameLock);
        frame = std::move(picture);
        fresh = true;
        return true;
    };

    double busy = 0; // time spent emulating, to report how much speed is left over
    int played = 0, skipped = 0, inRow = 0;
    struct { double since = 0, busy = 0; int frames = 0, skipped = 0; } recent; // for speed()
    DuoSkipDrawing = DuoSkipNext = false;
    // When emulation can't keep up, up to two frames in a row aren't drawn, so the game and
    // its sound keep their normal speed. The variable forces it, for testing.
    static const bool alwaysSkip = getenv("DUO_SKIP");
    auto behind = [&] {
        return audio ? gameSoundQueued() < target / 2 : SDL_GetPerformanceCounter() / freq - next > .02;
    };
    while (!quit && !done) {
        if (int c = command) {
            DuoFinish3D();
            if (c == RESET) { flushSave(); powerOn(); gameSoundClear(); }
            commandOk = c == SAVE ? saveSlot() : c == LOAD ? loadSlot() : true;
            command = NONE;
        }
        if (paused) {
            flushSave();
            SDL_Delay(8);
            next = SDL_GetPerformanceCounter() / freq;
            recent = {};
            continue;
        }

        nds->SetKeyMask(~keyState.load() & 0xFFF);
        uint32_t touch = touchState;
        if (touch >> 31) nds->TouchScreen((touch >> 8) & 0xFF, touch & 0xFF);
        else nds->ReleaseScreen();

        // Decided a frame ahead, because the 3D picture is started during the frame before.
        DuoSkipDrawing = DuoSkipNext;
        inRow = DuoSkipNext ? inRow + 1 : 0;
        DuoSkipNext = played > 30 && inRow < 2 && (alwaysSkip || behind());
        DuoDrewFrame = false;
        double frameStart = SDL_GetPerformanceCounter() / freq;
        nds->RunFrame();
        double frameEnd = SDL_GetPerformanceCounter() / freq;
        busy += frameEnd - frameStart;
        if (!recent.frames++) { recent.since = frameStart; DuoWait3D = 0; }
        recent.busy += frameEnd - frameStart;
        recent.skipped += !DuoDrewFrame;
        if (recent.frames == 120) {
            float n = recent.frames;
            std::lock_guard<std::mutex> l(frameLock);
            measured = {(float)(n / DS_FPS / (frameEnd - recent.since) * 100), (float)(recent.busy * 1000 / n),
                        DuoWait3D / 1000.f / n, recent.skipped * 100 / n};
            recent = {};
        }
        played++;

        skipped += !DuoDrewFrame;
        void *top, *bottom;
        if (DuoDrewFrame && nds->GPU.GetFramebuffers(&top, &bottom)) {
            std::lock_guard<std::mutex> l(frameLock);
            memcpy(frame.data(), top, W * H * 4);
            memcpy(frame.data() + W * H, bottom, W * H * 4);
            fresh = true;
        }
        frameCount++;

        while (int n = nds->SPU.ReadOutput(pcm.data(), 4096))
            if (audio) gameSoundQueue(pcm.data(), n * 4);

        if ((saveDirty || firmwareDirty) && SDL_GetTicks() - saveTouched > 500) flushSave();

        next += 1.0 / DS_FPS;
        double nowT = SDL_GetPerformanceCounter() / freq;
        if (audio) {
            double limit = nowT + 0.1;
            while (!quit && gameSoundQueued() > target &&
                   SDL_GetPerformanceCounter() / freq < limit)
                SDL_Delay(1);
        } else if (next > nowT) {
            SDL_Delay((uint32_t)((next - nowT) * 1000));
        }
        if (nowT - next > 0.25) next = nowT; // don't sprint to catch up after a stall
    }

    if ((ON_SWITCH || alwaysSkip) && played)
        fprintf(stderr, "%s: %d frames, %.1f ms each (16.7 is full speed), %d%% not drawn\n",
                                     std::filesystem::path(savePath).stem().c_str(), played, busy * 1000 / played, skipped * 100 / played);
    flushSave();
    gameSoundClear();
    done = true;
}
