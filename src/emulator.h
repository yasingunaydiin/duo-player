#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// DS button bits, in the order the hardware reports them.
enum DSKey : uint32_t {
    KEY_A = 1 << 0, KEY_B = 1 << 1, KEY_SELECT = 1 << 2, KEY_START = 1 << 3,
    KEY_RIGHT = 1 << 4, KEY_LEFT = 1 << 5, KEY_UP = 1 << 6, KEY_DOWN = 1 << 7,
    KEY_R = 1 << 8, KEY_L = 1 << 9, KEY_X = 1 << 10, KEY_Y = 1 << 11,
};

// The files a DS holds internally, dumped by each user from their own console.
enum SystemFile { BIOS9, BIOS7, FIRMWARE, SYSTEM_FILES };
enum class FileState { Missing, Wrong, Unverified, Good }; // Unverified: right size, unknown contents
const char* systemFileName(int which);
FileState checkSystemFile(const std::string& dir, int which);
// Which system file this looks like, judging by its size, or -1.
int identifySystemFile(const std::string& path);

struct BootOptions {
    std::string systemDir;
    bool useFiles = true;   // use the files above rather than melonDS's free BIOS
    bool direct = true;     // skip the DS menu
};

// Runs one DS game on its own thread. All public methods are for the UI thread.
struct HostThread;
class Emulator {
public:
    static constexpr int W = 256, H = 192;

    Emulator();
    ~Emulator();

    bool start(const std::string& rom, const BootOptions& options, std::string& error);
    void stop();                    // also writes any pending save
    bool finished() const { return done; }  // the game powered itself off

    void setPaused(bool p);

    // Save states: a snapshot of the whole console plus a picture of both screens.
    bool saveState(const std::string& path) { return execute(SAVE, path); }
    bool loadState(const std::string& path) { return execute(LOAD, path); }
    bool reset() { return execute(RESET, ""); }
    // Reads a save state's time and picture (top then bottom); false if there is none.
    static bool readSlot(const std::string& path, int64_t& when, std::vector<uint32_t>& picture);
    void setInput(uint32_t keys, bool touching, int x, int y);

    // Copies the newest frame (ARGB, W*H each); false if nothing new since last call.
    bool takeFrame(uint32_t* top, uint32_t* bottom);
    uint64_t frames() const { return frameCount; }

    struct Speed { float percent, frameMs, wait3dMs, skipped; }; // over the last two seconds or so
    Speed speed() { std::lock_guard<std::mutex> l(frameLock); return measured; }

    // Called by the core through platform.cpp.
    void onSave(const uint8_t* data, uint32_t len);
    void onFirmware(const uint8_t* data, uint32_t len);
    void onStop() { done = true; }

private:
    enum Command { NONE, SAVE, LOAD, RESET };
    bool execute(Command c, const std::string& path); // runs on the game's thread; waits for it
    void run();
    void flushSave();

    HostThread* thread = nullptr;
    std::atomic<bool> quit{false}, paused{false}, done{false};
    std::atomic<uint32_t> keyState{0}, touchState{0}; // touch: bit 31 = down, x << 8 | y
    std::atomic<uint64_t> frameCount{0};

    std::atomic<int> command{NONE};
    std::string commandPath;
    bool commandOk = false;
    uint32_t romId = 0;

    std::string savePath;
    BootOptions boot;
    std::vector<uint8_t> systemFiles[SYSTEM_FILES];
    std::unique_ptr<uint8_t[]> rom;
    uint32_t romSize = 0;
    std::vector<uint8_t> sram;
    bool saveDirty = false, firmwareDirty = false;
    uint32_t saveTouched = 0;

    std::mutex frameLock;
    std::vector<uint32_t> frame;
    bool fresh = false;
    Speed measured{};
};
