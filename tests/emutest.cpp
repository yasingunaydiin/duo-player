// Start/stop, pause, speed and save-file checks. Works on a copy of the ROM in a temp folder.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "emulator.h"
#include "FreeBIOS.h"
#include "SPI_Firmware.h"

namespace fs = std::filesystem;
static int failures = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); failures += !ok; }

static std::vector<uint8_t> slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    SDL_Init(SDL_INIT_AUDIO);
    fs::path dir = fs::temp_directory_path() / ("duo-test-" + std::to_string(SDL_GetPerformanceCounter()));
    fs::create_directories(dir);
    fs::path rom = dir / "game.nds", sav = dir / "game.sav";
    fs::copy_file(argv[1], rom);
    std::string err;
    const BootOptions free{dir.string(), false, true};
    {
        Emulator e;
        check(!e.start((dir / "missing.nds").string(), free, err), "missing game is refused");
        check(e.start(rom.string(), free, err), "game starts");
        SDL_Delay(1000);
        uint64_t a = e.frames();
        SDL_Delay(5000);
        double fps = (e.frames() - a) / 5.0;
        printf("      %.2f fps\n", fps);
        check(fps > 58.8 && fps < 60.8, "runs at DS speed");
        e.setPaused(true);
        SDL_Delay(100);
        a = e.frames();
        SDL_Delay(300);
        check(e.frames() == a, "pause stops the game");
        fs::path slot = dir / "game.state1", cutOff = dir / "cut.state1";
        int64_t when = 0;
        std::vector<uint32_t> pic;
        check(!e.loadState(slot.string()), "missing save state is refused");
        check(e.saveState(slot.string()), "save state saves");
        check(Emulator::readSlot(slot.string(), when, pic) && when > 0, "save state has a date and picture");
        auto whole = slurp(slot);
        std::ofstream(cutOff, std::ios::binary).write((char*)whole.data(), whole.size() / 2);
        check(!e.loadState(cutOff.string()), "damaged save state is refused");
        e.setPaused(false);
        SDL_Delay(500);
        check(e.loadState(slot.string()), "save state loads while running");
        e.setPaused(true);
        SDL_Delay(50);
        check(e.loadState(slot.string()) && e.saveState(cutOff.string()), "load then save works");
        auto again = slurp(cutOff);
        size_t diff = 0, skip = 24;
        for (size_t i = skip; i < whole.size() && i < again.size(); i++) diff += whole[i] != again[i];
        printf("      %zu bytes, %zu differ after load + save\n", whole.size(), diff);
        check(again.size() == whole.size() && diff < 256, "restored state matches the original");
        e.setPaused(false);
        a = e.frames();
        SDL_Delay(400);
        check(e.frames() > a + 15 && !e.finished(), "game keeps running after loading");
        check(e.reset(), "reset works");
        a = e.frames();
        SDL_Delay(400);
        check(e.frames() > a + 15, "game keeps running after reset");
        e.setPaused(true);
        SDL_Delay(100);
        std::vector<uint8_t> data(8192, 0xA5);
        e.onSave(data.data(), data.size()); // safe: the emulator thread is paused
        e.stop();
        check(slurp(sav) == data, "save is written on exit");
        check(!fs::exists(sav.string() + ".tmp"), "no temporary file left behind");
    }
    bool all = true;
    for (int i = 0; i < 8; i++) {
        Emulator e;
        all &= e.start(rom.string(), free, err);
        SDL_Delay(200);
        all &= e.frames() > 0;
    }
    check(all, "starts and stops 8 times");
    check(slurp(sav).size() == 8192, "existing save is left alone");
    {
        std::ofstream(dir / "bad.nds") << std::string(5000, 'x');
        Emulator e;
        e.start((dir / "bad.nds").string(), free, err);
        SDL_Delay(1500);
        check(true, "junk file doesn't crash");
    }
    { // the system file path, using melonDS's free BIOS and firmware saved as files
        const BootOptions own{dir.string(), true, true};
        Emulator e;
        check(!e.start(rom.string(), own, err) && err.find("bios9.bin") != std::string::npos, "missing system files are reported");
        auto b9 = melonDS::FreeBIOSGetNtrArm9();
        auto b7 = melonDS::FreeBIOSGetNtrArm7();
        melonDS::Firmware fw(0);
        auto put = [&](const char* n, const void* p, size_t len) { std::ofstream(dir / n, std::ios::binary).write((const char*)p, len); };
        put("bios9.bin", b9.data(), b9.size());
        put("bios7.bin", b7.data(), 100);
        put("firmware.bin", fw.Buffer(), fw.Length());
        check(!e.start(rom.string(), own, err) && err.find("bios7.bin") != std::string::npos, "wrong-sized file is reported");
        check(checkSystemFile(dir.string(), BIOS7) == FileState::Wrong, "wrong-sized file is flagged");
        put("bios7.bin", b7.data(), b7.size());
        check(checkSystemFile(dir.string(), BIOS9) == FileState::Unverified, "unknown BIOS is flagged");
        check(checkSystemFile(dir.string(), FIRMWARE) == FileState::Good, "firmware is accepted");
        check(e.start(rom.string(), own, err), "starts with system files");
        SDL_Delay(1000);
        check(e.frames() > 40 && !e.finished(), "runs with system files");
        check(!e.loadState((dir / "game.state1").string()), "save state from another BIOS is refused");
        e.setPaused(true);
        SDL_Delay(100);
        auto before = slurp(dir / "firmware.bin"), changed = before;
        changed[0x100] ^= 0xFF;
        e.onFirmware(changed.data(), changed.size());
        e.stop();
        check(slurp(dir / "firmware.bin") == changed && slurp(dir / "firmware.original.bin") == before,
              "firmware changes are saved and the original is kept");
    }
    fs::remove_all(dir);
    return failures != 0;
}
