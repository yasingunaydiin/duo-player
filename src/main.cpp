#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ctime>
#include <map>
#include <memory>
#include <sstream>
#include <tuple>

#include "emulator.h"
#include "host.h"
#include "sound.h"
#include "library.h"
#include "ui.h"

namespace fs = std::filesystem;

// Menu actions, shared by keyboard and gamepad.
enum Nav { N_NONE, N_UP, N_DOWN, N_LEFT, N_RIGHT, N_OK, N_BACK, N_MENU, N_DETAILS, N_MOVE };

static const SDL_Color NIGHT{21, 18, 40, 255}, PANEL{46, 37, 88, 255}, PANEL2{64, 52, 116, 255}, EDGE{124, 108, 184, 255},
    CREAM{255, 243, 214, 255}, FAINT{176, 164, 216, 255}, GOLD{255, 190, 92, 255}, TEAL{66, 190, 180, 255}, DARK{27, 22, 50, 255};

static float middle() { return (UI::W - UI::NORMAL) / 2; } // moves things made for the normal width to the middle
static constexpr float COVER_H = 320, COVER_Y = 118, SMALLER = .75f, SPACE = 32; // the row of games
static constexpr float DEFAULT_ASPECT = 1.1f; // a DS box
static constexpr Uint32 SPLASH_MS = 1900;
static constexpr float ABOUT_W = 740; // width of a game's description
static constexpr int LAYOUT_COUNT = 5, SLOTS = 4;
static const char* LAYOUTS[] = {"Side by side", "Large top screen", "Large touch screen", "Top and bottom",
                                "Vertical (turn the display)"};
enum { TURNED = 4 };
static const char* PAUSE[] = {"Resume", "Load", "Save", "Restart", "Library"};
enum { P_CONTINUE, P_LOAD, P_CREATE, P_RESET, P_QUIT, PAUSE_COUNT };

static Uint32 filmClock = 0; // while filming (see main), time moves one step per frame
static Uint32 ticks() { return filmClock ? filmClock : std::max(1u, SDL_GetTicks()); }
static float easeOut(float t) { return 1 - (1 - t) * (1 - t) * (1 - t); }

// Pictures, one character per pixel.
static const std::vector<const char*> PIC_PAUSE[] = {
    {"##......", "####....", "######..", "########", "########", "######..", "####....", "##......"},
    {"...##...", "...##...", "...##...", "########", ".######.", "..####..", "...##...", "########"},
    {"#######.", "#..##.##", "#..##..#", "#......#", "#.####.#", "#.####.#", "#.####.#", "########"},
    {"..####.#", ".##..###", "##...###", "#.......", "#......#", "##....##", ".##..##.", "..####.."},
    {"###.####", "#.#.#..#", "#.#.#..#", "###.####", "........", "####.###", "#..#.#.#", "####.###"}};
static const std::vector<const char*> PIC_LEFT{"..#", ".##", "###", ".##", "..#"}, PIC_RIGHT{"#..", "##.", "###", "##.", "#.."},
    PIC_STAR{"..#..", ".###.", "#####", ".###.", "..#.."};

struct App {
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    UI ui;
    std::string gamesDir, systemDir;
    std::vector<Game> games;
    std::vector<SDL_Texture*> covers;

    // The row of games: the chosen one is in the middle and larger.
    std::vector<float> aspect, size; // each cover's shape, and its size now (SMALLER to 1)
    std::vector<bool> hasArt;
    float shift = 0;                 // how far the row still has to slide
    bool arranging = false;
    int from = 0;                    // where the game being moved came from
    int sel = 0;
    bool settings = false, details = false;
    Uint32 splashStart = 0;
    std::string message;         // shown as a dialog until dismissed

    std::unique_ptr<Emulator> emu;
    std::string playing;
    std::string playingPath;
    bool menu = false;
    int menuSel = 0, layout = 0;
    bool useFiles = true, directBoot = true;
    bool wideMonitor = false, wide = false; // the setting, and whether it's used now
    FileState fileState[SYSTEM_FILES] = {};
    struct Slot { bool used = false; std::string when; SDL_Texture* pic[2] = {}; } slots[SLOTS];
    int slotSel = -1;            // focused slot in the pause screen, or -1 when in the menu
    std::function<void()> confirm;   // what "Yes" does while a question is shown
    bool yes = false;
    SDL_Texture *raw[2] = {}, *big[2] = {};
    bool touching = false;
    SDL_GameController* pad = nullptr;
    Uint32 padRepeat = 0;
    Nav padHeld = N_NONE;
    bool chord = false, stickHeld = false;
    bool finger = false;
    // Transitions: the picture closes block by block, and opens again on the next one.
    static constexpr Uint32 FADE_MS = 320, BOUNCE_MS = 380, ZOOM_MS = 360;
    Uint32 leaving = 0, arriving = 0;  // closing a game, then opening the library
    Uint32 launching = 0, zooming = 0; // closing the library while the game loads, then opening the game
    Uint32 tipUntil = 0;               // shows how to open the pause screen until then
    float pageShown = 1, pauseShown = 0; // 0..1: a page or panel slides into place
    std::unique_ptr<Emulator> loading;
    HostThread* loader = nullptr;
    std::atomic<int> loadResult{0};    // 1 ok, 2 failed
    std::string loadError;
    bool sounded = false;
    float fingerX = 0, fingerY = 0;
    bool running = true;

    void rescan(const std::string& select = "") {
        for (auto* t : covers) SDL_DestroyTexture(t);
        covers.clear();
        games = scanLibrary(gamesDir);
        applyOrder();
        covers.resize(games.size());
        arranging = editing = false;
        for (size_t i = 0; i < games.size(); i++)
            if (games[i].path == select) sel = (int)i;
        sel = std::clamp(sel, 0, std::max(0, (int)games.size() - 1));
        aspect.assign(games.size(), DEFAULT_ASPECT);
        size.assign(games.size(), SMALLER);
        hasArt.assign(games.size(), false);
        for (size_t i = 0; i < games.size(); i++) hasArt[i] = !UI::findArt(games[i], aspect[i]).empty();
        if (!games.empty()) size[sel] = 1;
        shift = 0;
    }

    // --- The user's own order, kept as a list of files. New games go at the end. ---
    std::string orderPath() const { return systemDir + "/order.txt"; }
    std::string orderName(const Game& g) const { return fs::path(g.path).lexically_relative(gamesDir).generic_string(); }
    void applyOrder() {
        std::map<std::string, int> at;
        std::ifstream f(orderPath());
        for (std::string line; std::getline(f, line);) at.emplace(line, (int)at.size());
        auto rank = [&](const Game& g) { auto it = at.find(orderName(g)); return it == at.end() ? (int)at.size() : it->second; };
        std::stable_sort(games.begin(), games.end(), [&](const Game& a, const Game& b) { return rank(a) < rank(b); });
    }
    void saveOrder() {
        std::error_code ec;
        fs::create_directories(systemDir, ec);
        std::ofstream f(orderPath());
        for (auto& g : games) f << orderName(g) << "\n";
        if (!f.flush()) message = "The new order couldn't be saved.";
    }

    // --- Details: what the user wrote in <game>.txt, plus the time played ---
    struct About { std::string publisher, released, players; std::vector<std::string> lines; SDL_Texture* picture = nullptr; } about;
    static constexpr int PAGE_LINES = 9;
    int page = 0;
    int pages() const { return std::max(1, ((int)about.lines.size() + PAGE_LINES - 1) / PAGE_LINES); }

    void openDetails() {
        const Game& g = games[sel];
        if (about.picture) SDL_DestroyTexture(about.picture);
        about = {};
        about.publisher = g.publisher;
        about.picture = ui.loadImage(withExtension(g.path, ".title.png")); // the title screen, or else the cover
        std::ifstream f(withExtension(g.path, ".txt"));
        bool top = true; // "Name: value" lines come first, then the description
        for (std::string line; std::getline(f, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (top) {
                auto value = [&](const char* name, std::string& to) {
                    const size_t n = strlen(name);
                    if (line.compare(0, n, name)) return false;
                    to = line.substr(std::min(line.size(), line.find_first_not_of(' ', n)));
                    return true;
                };
                if (value("Released:", about.released) || value("Players:", about.players) || value("Publisher:", about.publisher)) continue;
                if (line.empty()) continue;
                top = false;
            }
            wrap(line);
        }
        while (!about.lines.empty() && about.lines.back().empty()) about.lines.pop_back();
        page = 0;
        pageShown = 0;
        details = true;
    }
    void wrap(const std::string& text) { // adds a paragraph to the description, split to fit
        std::istringstream words(text);
        std::string line;
        for (std::string w; words >> w;) {
            if (!line.empty() && ui.textWidth(line + " " + w, UI::BODY) > ABOUT_W) { about.lines.push_back(line); line.clear(); }
            line += (line.empty() ? "" : " ") + w;
        }
        if (about.lines.size() % PAGE_LINES || !line.empty()) about.lines.push_back(line); // no empty line at the top of a page
    }

    std::map<std::string, double> played; // seconds, by the name used in the order file
    std::string playingName;
    std::string playedPath() const { return systemDir + "/playtime.txt"; }
    void loadPlayed() {
        played.clear();
        std::ifstream f(playedPath());
        double t;
        for (std::string name; f >> t && std::getline(f >> std::ws, name);) played[name] = t;
    }
    bool savePlayed(bool always = false) {
        if (played.empty() && !always) return true;
        std::ofstream f(playedPath());
        for (auto& p : played) f << (long long)p.second << " " << p.first << "\n";
        return (bool)f.flush();
    }
    std::string playTime() const {
        auto it = played.find(orderName(games[sel]));
        const long long m = it == played.end() ? 0 : (long long)it->second / 60;
        if (it == played.end()) return "Not played yet";
        if (m < 1) return "Play time: less than 1 min.";
        return "Play time: " + (m >= 60 ? std::to_string(m / 60) + " hr., " : "") + std::to_string(m % 60) + " min.";
    }

    // --- The row of games ---
    float coverW(int i) const { return std::min(COVER_H * aspect[i], 560.f); }
    float coverH(int i) const { return coverW(i) / aspect[i]; }
    float step(int a) const { return (coverW(a) * size[a] + coverW(a + 1) * size[a + 1]) / 2 + SPACE; } // from a cover to the next
    // Where each cover is drawn: from the chosen one outwards, standing on one line.
    SDL_FRect cardRect(int i) const {
        float x = UI::W / 2 + shift;
        for (int k = sel; k < i; k++) x += step(k);
        for (int k = sel; k > i; k--) x -= step(k - 1);
        const float w = coverW(i) * size[i], h = coverH(i) * size[i];
        return {UI::snap(x - w / 2), UI::snap(COVER_Y + COVER_H - h), UI::snap(w), UI::snap(h)};
    }
    void select(int i) {
        if (i == sel || i < 0 || i >= (int)games.size()) return;
        const SDL_FRect r = cardRect(i);
        shift = r.x + r.w / 2 - UI::W / 2;
        sel = i;
    }

    // --- Changing the play time by hand, from the details window ---
    bool editing = false;
    int editField = 0, edited[2] = {}, editRun = 0; // hours and minutes; how long a direction has been held
    Uint32 editedAt = 0;
    static SDL_FRect editRect(int i) { return {middle() + (i ? 660.f : 460.f), 308, 160, 72}; }
    static SDL_FRect editButton(int i) { return {middle() + (i ? 652.f : 448.f), 448, 180, 56}; } // Cancel, Save
    void editTime() {
        auto it = played.find(orderName(games[sel]));
        const long long m = it == played.end() ? 0 : (long long)it->second / 60;
        edited[0] = (int)std::min(m / 60, 9999LL);
        edited[1] = (int)(m % 60);
        editField = editRun = 0;
        editing = true;
    }
    void editBy(int dir) { // goes faster while held
        editRun = ticks() - editedAt < 160 ? editRun + 1 : 0;
        editedAt = ticks();
        const int size = editField ? 60 : 10000, step = editRun < 10 ? 1 : editField ? 5 : editRun < 40 ? 10 : 100;
        edited[editField] = ((edited[editField] + dir * step) % size + size) % size;
    }
    void endEdit(bool save) {
        editing = false;
        if (!save) return;
        const std::string name = orderName(games[sel]);
        const long long m = edited[0] * 60LL + edited[1];
        auto it = played.find(name);
        if ((it == played.end() ? 0 : (long long)it->second / 60) == m) return; // unchanged: keep the seconds
        if (m) played[name] = m * 60.;
        else played.erase(name);
        if (!savePlayed(true)) message = "The play time couldn't be saved.";
    }

    // --- Moving a game: it trades places with its neighbours ---
    void pickUp() {
        if (games.size() < 2) return;
        from = sel;
        arranging = true;
        play(SND_PICK);
    }
    void swapWith(int to) {
        std::swap(games[sel], games[to]);
        std::swap(covers[sel], covers[to]);
        std::swap(aspect[sel], aspect[to]);
        std::swap(size[sel], size[to]);
        const bool a = hasArt[sel];
        hasArt[sel] = hasArt[to];
        hasArt[to] = a;
        sel = to;
    }
    void carry(Nav n) {
        const int to = sel + (n == N_LEFT ? -1 : n == N_RIGHT ? 1 : 0);
        if (to == sel || to < 0 || to >= (int)games.size()) return;
        const float w = step(std::min(sel, to));
        swapWith(to);
        shift = n == N_LEFT ? -w * .4f : w * .4f;
        play(SND_CARRY);
    }
    void putDown(bool keep) {
        while (!keep && sel != from) swapWith(sel + (from > sel ? 1 : -1));
        arranging = editing = false;
        play(SND_DROP);
        if (keep && sel != from) saveOrder();
    }

    std::string settingsPath() const { return systemDir + "/settings.txt"; }
    void loadSettings() {
        std::ifstream f(settingsPath());
        int v;
        if (!(f >> v)) return;
        layout = std::clamp(v, 0, LAYOUT_COUNT - 1);
        std::string key;
        while (f >> key >> v) {
            if (key == "systemfiles") useFiles = v;
            if (key == "directboot") directBoot = v;
            if (key == "widemonitor") wideMonitor = v;
        }
    }
    void saveSettings() {
        std::error_code ec;
        fs::create_directories(systemDir, ec);
        std::ofstream(settingsPath()) << layout << "\nsystemfiles " << useFiles << "\ndirectboot " << directBoot << "\nwidemonitor " << wideMonitor << "\n";
    }
    void checkFiles() { for (int i = 0; i < SYSTEM_FILES; i++) fileState[i] = checkSystemFile(systemDir, i); }
    std::string neededFiles() const {
        std::string s;
        for (int i = 0; i < SYSTEM_FILES; i++)
            if (fileState[i] <= FileState::Wrong) s += (s.empty() ? "" : ", ") + std::string(systemFileName(i));
        return s;
    }
    void setLayout(int v) {
        layout = (v + LAYOUT_COUNT) % LAYOUT_COUNT;
        saveSettings();
    }
    void toggleFullscreen() {
        bool full = SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN_DESKTOP;
        SDL_SetWindowFullscreen(win, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
    }

    void launch(int i) {
        if (i < 0 || i >= (int)games.size()) return;
        const Game& g = games[i];
        if (g.dsiOnly) { message = "This game only runs on a DSi, which isn't supported."; return; }
        checkFiles();
        if (useFiles && !neededFiles().empty()) {
            ask("Duo needs system files from your own DS:\n" + neededFiles() + ". Open Settings?", [this] {
                openSettings();
                menuSel = O_FILES;
            });
            return;
        }
        sel = i;
        play(SND_START);
        soundOpen();
        launching = ticks();
        loadResult = 0;
        loadError.clear();
        loading = std::make_unique<Emulator>();
        auto load = [this, path = g.path, options = BootOptions{systemDir, useFiles, directBoot}] {
            loadResult = loading->start(path, options, loadError) ? 1 : 2;
        };
        loader = threadStart(load, CORE_GAME); // big games take a while to read from an SD card
        if (!loader) load();
    }
    void finishLaunching() {
        if (!launching || !loadResult || ticks() - launching < BOUNCE_MS) return;
        endLoader();
        launching = 0;
        if (loadResult == 2) { loading.reset(); message = loadError; return; }
        emu = std::move(loading);
        playing = games[sel].title;
        playingPath = games[sel].path;
        playingName = orderName(games[sel]);
        menu = touching = false;
        pauseShown = 0;
        zooming = ticks();
        for (auto* t : big) { // start black rather than with the last game's picture
            SDL_SetRenderTarget(ren, t);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
        }
        SDL_SetRenderTarget(ren, nullptr);
    }
    void endLoader() {
        if (loader) threadFree(loader);
        loader = nullptr;
    }
    bool busy() const { return leaving || arriving || launching || zooming; }

    void closeGame() {
        emu.reset();
        savePlayed();
        menu = false;
        zooming = leaving = tipUntil = 0;
        pauseShown = 0;
        arriving = ticks();
        SDL_FlushEvents(SDL_KEYDOWN, SDL_KEYUP);
    }

    // --- Menu sounds ---
    void play(Sound s) { playSound(s); sounded = true; }
    // Does something and plays the fitting sound if it changed anything and didn't play its own.
    template <class F> void act(bool moving, F f) {
        auto state = [this] {
            return std::make_tuple(sel, arranging, settings, details, menuSel, slotSel, yes, menu, message, layout, useFiles, directBoot, wideMonitor, page, editing, editField, edited[0], edited[1]);
        };
        const bool wall = !emu && !settings && !details && message.empty();
        auto before = state();
        sounded = false;
        f();
        if (!sounded && state() != before) play(!moving ? SND_SELECT : wall ? SND_BROWSE : SND_MOVE);
    }

    void addSystemFile(const std::string& file, int which) {
        fs::path dst = fs::path(systemDir) / systemFileName(which);
        std::error_code ec;
        fs::create_directories(systemDir, ec);
        if (fs::equivalent(file, dst, ec)) return;
        ec.clear();
        fs::copy_file(file, dst, fs::copy_options::overwrite_existing, ec);
        checkFiles();
        confirm = nullptr; // several files may arrive at once: a message replaces an open question
        if (ec) { message = "Couldn't copy the file: " + ec.message(); return; }
        std::string rest = neededFiles();
        message = "Added " + std::string(systemFileName(which)) + ".\n" + (rest.empty() ? "All system files are in place." : "Still needed: " + rest);
    }
    void openSystemFolder() {
        std::error_code ec;
        fs::create_directories(systemDir, ec);
#ifdef _WIN32
        if (SDL_OpenURL(fs::path(systemDir).make_preferred().string().c_str())) message = "Put the files in " + systemDir;
        return;
#endif
        std::string url = "file://";
        char hex[4];
        for (unsigned char c : systemDir)
            if (isalnum(c) || strchr("/-_.~", c)) url += (char)c;
            else { snprintf(hex, sizeof hex, "%%%02X", c); url += hex; }
        if (SDL_OpenURL(url.c_str())) message = "Put the files in " + systemDir;
    }

    void addDropped(const std::string& file) {
        fs::path src(file);
        std::string ext = src.extension().string();
        for (char& c : ext) c = (char)tolower((unsigned char)c);
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg") { // box art for the selected game
            if (games.empty()) return;
            const std::string game = games[sel].path;
            if (hasArt[sel]) { message = "This game already has box art in the games folder."; return; }
            std::error_code ec;
            fs::copy_file(src, withExtension(game, ext), ec);
            if (ec) message = "Couldn't copy the picture: " + ec.message();
            else rescan(game);
            return;
        }
        if (ext != ".nds") {
            int which = identifySystemFile(file);
            if (ext == ".zip" || ext == ".7z" || which < 0)
                message = "Add .nds games, box art pictures,\nor BIOS and firmware files from a DS.";
            else if (checkSystemFile(systemDir, which) != FileState::Missing)
                ask("Replace your current " + std::string(systemFileName(which)) + "?", [this, file, which] { addSystemFile(file, which); });
            else addSystemFile(file, which);
            return;
        }
        fs::path dst = fs::path(gamesDir) / src.filename();
        std::error_code ec;
        if (!fs::exists(dst)) fs::copy_file(src, dst, ec);
        if (ec) message = "Couldn't copy the game: " + ec.message();
        else rescan(dst.string());
    }

    // --- Game screens ---
    void screenRects(SDL_FRect out[2]) const {
        auto fit = [](float x, float y, float w) { return SDL_FRect{x, y, w, w * .75f}; };
        if (wide && layout < 3) switch (layout) {
        case 0: out[0] = fit(12, 44.25f, 842); out[1] = fit(866, 44.25f, 842); return;
        case 1: out[0] = fit(58, 15, 920); out[1] = fit(994, 204, 668); return;
        case 2: out[1] = fit(742, 15, 920); out[0] = fit(58, 204, 668); return;
        }
        const float m = middle();
        switch (layout) {
        case 0: out[0] = fit(12, 124.5f, 622); out[1] = fit(646, 124.5f, 622); break;
        case 1: out[0] = fit(58, 36, 864); out[1] = fit(938, 471, 284); break;
        case 2: out[1] = fit(358, 36, 864); out[0] = fit(58, 471, 284); break;
        case TURNED: // the picture's top is at the left edge: turn the display clockwise
            out[0] = {m + 100, 0, 540, 720}; out[1] = {m + 640, 0, 540, 720}; break;
        default: out[0] = fit(m + 402.7f, 0, 474.6f); out[1] = fit(m + 402.7f, 364, 474.6f); break;
        }
    }

    bool hasPad() const { return ON_SWITCH || pad; }
    bool button(SDL_GameControllerButton b) const { return ON_SWITCH ? padButton(b) : SDL_GameControllerGetButton(pad, b); }
    int axis(SDL_GameControllerAxis a) const { return ON_SWITCH ? padAxis(a) : SDL_GameControllerGetAxis(pad, a); }

    void sendInput() {
        uint32_t keys = 0;
        const Uint8* k = SDL_GetKeyboardState(nullptr);
        static const struct { SDL_Scancode sc; uint32_t key; } map[] = {
            {SDL_SCANCODE_UP, KEY_UP}, {SDL_SCANCODE_DOWN, KEY_DOWN}, {SDL_SCANCODE_LEFT, KEY_LEFT},
            {SDL_SCANCODE_RIGHT, KEY_RIGHT}, {SDL_SCANCODE_X, KEY_A}, {SDL_SCANCODE_Z, KEY_B},
            {SDL_SCANCODE_S, KEY_X}, {SDL_SCANCODE_A, KEY_Y}, {SDL_SCANCODE_Q, KEY_L}, {SDL_SCANCODE_W, KEY_R},
            {SDL_SCANCODE_RETURN, KEY_START}, {SDL_SCANCODE_RSHIFT, KEY_SELECT}, {SDL_SCANCODE_BACKSPACE, KEY_SELECT}};
        if (!(SDL_GetModState() & KMOD_GUI))
            for (auto& m : map) if (k[m.sc]) keys |= m.key;
        if (hasPad()) {
            // Mapped by position, so the right-hand button is A as on a DS or Switch.
            static const struct { SDL_GameControllerButton b; uint32_t key; } pmap[] = {
                {SDL_CONTROLLER_BUTTON_B, KEY_A}, {SDL_CONTROLLER_BUTTON_A, KEY_B}, {SDL_CONTROLLER_BUTTON_Y, KEY_X},
                {SDL_CONTROLLER_BUTTON_X, KEY_Y}, {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, KEY_L},
                {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, KEY_R}, {SDL_CONTROLLER_BUTTON_START, KEY_START},
                {SDL_CONTROLLER_BUTTON_BACK, KEY_SELECT}, {SDL_CONTROLLER_BUTTON_DPAD_UP, KEY_UP},
                {SDL_CONTROLLER_BUTTON_DPAD_DOWN, KEY_DOWN}, {SDL_CONTROLLER_BUTTON_DPAD_LEFT, KEY_LEFT},
                {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, KEY_RIGHT}};
            for (auto& m : pmap) if (button(m.b)) keys |= m.key;
            int x = axis(SDL_CONTROLLER_AXIS_LEFTX), y = axis(SDL_CONTROLLER_AXIS_LEFTY);
            if (x < -14000) keys |= KEY_LEFT;
            if (x > 14000) keys |= KEY_RIGHT;
            if (y < -14000) keys |= KEY_UP;
            if (y > 14000) keys |= KEY_DOWN;
        }

        int mx, my, tx = 0, ty = 0;
        float lx, ly;
        SDL_GetMouseState(&mx, &my);
        SDL_RenderWindowToLogical(ren, mx, my, &lx, &ly);
        if (ON_SWITCH) { lx = fingerX; ly = fingerY; }
        if (touching) {
            SDL_FRect r[2];
            screenRects(r);
            float u = (lx - r[1].x) / r[1].w, v = (ly - r[1].y) / r[1].h;
            if (layout == TURNED) { float w = u; u = 1 - v; v = w; }
            tx = std::clamp((int)(u * 256), 0, 255);
            ty = std::clamp((int)(v * 192), 0, 191);
        }
        emu->setInput(keys, touching, tx, ty);
    }

    // --- Pause screen ---
    std::string slotPath(int i) const { return withExtension(playingPath, ".state" + std::to_string(i + 1)); }

    void readSlots() {
        std::vector<uint32_t> px;
        for (int i = 0; i < SLOTS; i++) {
            Slot& s = slots[i];
            int64_t when = 0;
            s.used = Emulator::readSlot(slotPath(i), when, px);
            if (!s.used) continue;
            time_t t = (time_t)when;
            char buf[40];
            tm local = localTime(t);
            strftime(buf, sizeof buf, "%d %b %Y, %H:%M", &local);
            s.when = buf[0] == '0' ? buf + 1 : buf;
            for (int k = 0; k < 2; k++) {
                if (!s.pic[k]) {
                    s.pic[k] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, Emulator::W, Emulator::H);
                    SDL_SetTextureBlendMode(s.pic[k], SDL_BLENDMODE_NONE);
                }
                SDL_UpdateTexture(s.pic[k], nullptr, px.data() + k * Emulator::W * Emulator::H, Emulator::W * 4);
            }
        }
    }
    void openMenu() {
        menu = true;
        menuSel = 0;
        pauseShown = 0;
        slotSel = -1;
        touching = false;
        emu->setInput(0, false, 0, 0);
        emu->setPaused(true);
        savePlayed();
        readSlots();
    }
    void closeMenu() { menu = false; emu->setPaused(false); }

    void ask(const std::string& question, std::function<void()> action) {
        message = question;
        confirm = std::move(action);
        yes = false;
    }
    void finishLeaving() {
        if (leaving && ticks() - leaving >= FADE_MS) closeGame(); // also writes the save
    }
    void answer(bool y) {
        auto action = std::move(confirm);
        confirm = nullptr;
        message.clear();
        if (y && action) action();
    }

    bool showsSlots() const { return menuSel == P_LOAD || menuSel == P_CREATE; }
    void menuPick(int i) {
        menuSel = i;
        if (i == P_CONTINUE) closeMenu();
        else if (showsSlots()) slotSel = 0;
        else if (i == P_RESET) ask("Reset the game? Unsaved progress will be lost.", [this] { emu->reset(); closeMenu(); });
        else ask("Quit this game? Unsaved progress will be lost.", [this] { play(SND_LEAVE); leaving = ticks(); });
    }
    void slotPick(int i) {
        slotSel = i;
        if (menuSel == P_LOAD) {
            if (!slots[i].used) return;
            if (emu->loadState(slotPath(i))) closeMenu();
            else message = "This save state couldn't be loaded. It may belong to\nanother game file or a different BIOS setting.";
            return;
        }
        auto store = [this, i] {
            if (!emu->saveState(slotPath(i))) message = "The save state couldn't be saved.";
            readSlots();
        };
        if (slots[i].used) ask("Replace the save state in slot " + std::to_string(i + 1) + "?", store);
        else store();
    }
    static SDL_FRect pausePanel() { return {middle() + 180, 96, 920, 528}; }
    static SDL_FRect pauseRow(int i) { return {middle() + 212 + i * 172.f, 178, 168, 116}; }
    static SDL_FRect slotRect(int i) { return {middle() + 212 + i * 215.f, 330, 211, 214}; }
    static SDL_FRect answerRect(int i) { return {UI::W / 2 + (i ? 12.f : -204.f), 392, 192, 56}; }

    // --- Settings ---
    enum { O_LAYOUT, O_FILES, O_FILE1, O_DIRECT = O_FILE1 + SYSTEM_FILES, O_DISPLAY, OPTIONS };
    static bool asSwitch() { static const bool b = ON_SWITCH || getenv("DUO_AS_SWITCH"); return b; } // the variable is for testing
    static SDL_FRect optionRect(int i) { return {middle() + 190, 104 + i * 64.f, 900, 56}; }
    static SDL_FRect tabRect(int i) { return {middle() + (i ? 1010.f : 860.f), 24, i ? 200.f : 138.f, 52}; }
    void openSettings() {
        play(SND_OPEN);
        settings = true;
        details = false;
        pageShown = 0;
        menuSel = 0;
        checkFiles();
    }
    void closePage() { settings = details = false; pageShown = 0; }
    void optionPick(int i) {
        menuSel = i;
        if (i == O_LAYOUT) setLayout(layout + 1);
        else if (i == O_FILES) { useFiles = !useFiles; saveSettings(); }
        else if (i == O_DIRECT) { directBoot = !directBoot; saveSettings(); }
        else if (i == O_DISPLAY && asSwitch()) { wideMonitor = !wideMonitor; saveSettings(); }
        else if (i == O_DISPLAY) toggleFullscreen();
        else openSystemFolder();
    }

    // --- Input ---
    void nav(Nav n) { act(n >= N_UP && n <= N_RIGHT, [&] { navigate(n); }); }
    void navigate(Nav n) {
        if (busy()) return;
        if (splashStart) { splashStart = 0; return; }
        if (confirm) {
            if (n == N_LEFT || n == N_RIGHT) yes = !yes;
            else if (n == N_OK) answer(yes);
            else if (n == N_BACK || n == N_MENU) answer(false);
            return;
        }
        if (!message.empty()) { if (n == N_OK || n == N_BACK) message.clear(); return; }
        if (emu) {
            if (!menu) { if (n == N_MENU) { play(SND_OPEN); openMenu(); } return; }
            if (n == N_MENU) { closeMenu(); return; }
            if (n == N_DETAILS) { setLayout(layout + 1); return; }
            if (slotSel >= 0) {
                if (n == N_LEFT) slotSel = (slotSel + SLOTS - 1) % SLOTS;
                if (n == N_RIGHT) slotSel = (slotSel + 1) % SLOTS;
                if (n == N_OK) slotPick(slotSel);
                else if (n == N_BACK || n == N_UP) slotSel = -1;
                return;
            }
            if (n == N_LEFT) menuSel = (menuSel + PAUSE_COUNT - 1) % PAUSE_COUNT;
            if (n == N_RIGHT) menuSel = (menuSel + 1) % PAUSE_COUNT;
            if (n == N_OK || (n == N_DOWN && showsSlots())) menuPick(menuSel);
            else if (n == N_BACK) closeMenu();
            return;
        }
        if (settings) {
            if (n == N_UP) menuSel = (menuSel + OPTIONS - 1) % OPTIONS;
            if (n == N_DOWN) menuSel = (menuSel + 1) % OPTIONS;
            if (menuSel == O_LAYOUT && (n == N_LEFT || n == N_RIGHT)) setLayout(layout + (n == N_LEFT ? -1 : 1));
            if (n == N_OK) optionPick(menuSel);
            else if (n == N_BACK || n == N_MENU) closePage();
            return;
        }
        if (editing) {
            if (n == N_LEFT || n == N_RIGHT) editField = !editField;
            else if (n == N_UP || n == N_DOWN) editBy(n == N_UP ? 1 : -1);
            else if (n == N_OK) endEdit(true);
            else if (n == N_BACK || n == N_MENU) endEdit(false);
            return;
        }
        if (details) {
            if (n == N_MOVE) editTime();
            else if ((n == N_OK || n == N_RIGHT) && pages() > 1) page = (page + 1) % pages();
            else if (n == N_LEFT && pages() > 1) page = (page + pages() - 1) % pages();
            else if (n == N_BACK || n == N_MENU || n == N_DETAILS) closePage();
            return;
        }
        if (arranging) {
            if (n == N_LEFT || n == N_RIGHT) carry(n);
            else if (n == N_MOVE || n == N_OK) putDown(true);
            else if (n == N_BACK || n == N_MENU) putDown(false);
            return;
        }
        if (n == N_UP || n == N_MENU) { openSettings(); return; }
        if (games.empty()) return;
        if (n == N_MOVE) pickUp();
        if (n == N_LEFT) select(sel - 1);
        if (n == N_RIGHT) select(sel + 1);
        if (n == N_DETAILS) openDetails();
        if (n == N_OK) launch(sel);
    }

    void menuButton() {
        if (busy()) return;
        if (emu || splashStart || confirm) nav(N_MENU);
        else act(false, [this] {
            if (!message.empty()) message.clear();
            else if (editing) endEdit(false);
            else if (arranging) putDown(false);
            else if (settings) closePage();
            else openSettings();
        });
    }

    // The Switch's touchscreen acts as a mouse.
    void pollTouch() {
        float x, y;
        bool down = hostTouch(x, y);
        if (down) { fingerX = x * UI::W / UI::NORMAL; fingerY = y; }
        if (down == finger) return;
        finger = down;
        SDL_Event e{};
        if (down) {
            e.type = SDL_MOUSEMOTION;
            e.motion.x = (int)fingerX;
            e.motion.y = (int)fingerY;
            event(e);
            e = {};
        }
        e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.x = (int)fingerX;
        e.button.y = (int)fingerY;
        event(e);
    }

    void pollPad() {
        if (!hasPad()) return;
        auto b = [&](SDL_GameControllerButton x) { return button(x); };
        // ZL + ZR together: the pause screen in a game, Settings in the library.
        bool both = axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000 && axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000;
        if (both && !chord) menuButton();
        chord = both;
        // Pressing the right stick switches the screen layout during a game.
        bool stick = b(SDL_CONTROLLER_BUTTON_RIGHTSTICK);
        if (stick && !stickHeld && emu && !menu) setLayout(layout + 1);
        stickHeld = stick;

        int x = axis(SDL_CONTROLLER_AXIS_LEFTX), y = axis(SDL_CONTROLLER_AXIS_LEFTY);
        Nav now = N_NONE;
        if (b(SDL_CONTROLLER_BUTTON_DPAD_UP) || y < -18000) now = N_UP;
        else if (b(SDL_CONTROLLER_BUTTON_DPAD_DOWN) || y > 18000) now = N_DOWN;
        else if (b(SDL_CONTROLLER_BUTTON_DPAD_LEFT) || x < -18000) now = N_LEFT;
        else if (b(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || x > 18000) now = N_RIGHT;
        else if (b(SDL_CONTROLLER_BUTTON_B)) now = N_OK;
        else if (b(SDL_CONTROLLER_BUTTON_A)) now = N_BACK;
        else if (b(SDL_CONTROLLER_BUTTON_Y)) now = N_DETAILS;
        else if (b(SDL_CONTROLLER_BUTTON_X)) now = N_MOVE; // Y on a Switch controller
        Uint32 t = SDL_GetTicks();
        bool dir = now >= N_UP && now <= N_RIGHT;
        if (now != padHeld) {
            padHeld = now;
            padRepeat = t + 380;
            if (now && !(emu && !menu)) nav(now);
        } else if (dir && (Sint32)(t - padRepeat) >= 0) {
            padRepeat = t + 90;
            if (!(emu && !menu)) nav(now);
        }
    }

    static bool inside(const SDL_FRect& r, float x, float y) {
        return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
    }
    int cardAt(float x, float y) const {
        if (!games.empty() && inside(cardRect(sel), x, y)) return sel;
        for (int i = 0; i < (int)games.size(); i++) if (inside(cardRect(i), x, y)) return i;
        return -1;
    }

    void event(const SDL_Event& e) {
        switch (e.type) {
        case SDL_QUIT: running = false; break;
        case SDL_DROPFILE:
            if (!emu && !busy() && !arranging) addDropped(e.drop.file);
            SDL_free(e.drop.file);
            break;
        case SDL_CONTROLLERDEVICEADDED:
            if (!pad) pad = SDL_GameControllerOpen(e.cdevice.which);
            break;
        case SDL_CONTROLLERDEVICEREMOVED:
            if (pad && e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
                SDL_GameControllerClose(pad);
                pad = nullptr;
                if (emu && !menu) openMenu();
            }
            break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) checkFiles();
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST && emu && !menu && !zooming) openMenu();
            break;
        case SDL_KEYDOWN: {
            SDL_Keycode k = e.key.keysym.sym;
            if ((k == SDLK_f && (e.key.keysym.mod & KMOD_GUI)) || k == SDLK_F11) {
                if (e.key.repeat) break;
                toggleFullscreen();
                break;
            }
            if (k == SDLK_TAB && emu && !e.key.repeat) { setLayout(layout + 1); break; }
            Nav n = k == SDLK_UP ? N_UP : k == SDLK_DOWN ? N_DOWN : k == SDLK_LEFT ? N_LEFT : k == SDLK_RIGHT ? N_RIGHT
                  : (k == SDLK_RETURN || k == SDLK_x) ? N_OK : k == SDLK_z ? N_BACK : k == SDLK_s ? N_DETAILS : k == SDLK_a ? N_MOVE : k == SDLK_ESCAPE ? N_MENU : N_NONE;
            if (n == N_MENU && !message.empty()) n = N_BACK;
            if (e.key.repeat && n >= N_OK) break;
            if (n) nav(n);
            break;
        }
        case SDL_MOUSEWHEEL:
            if (!emu && message.empty()) nav(e.wheel.y > 0 ? (settings ? N_UP : N_LEFT) : e.wheel.y < 0 ? (settings ? N_DOWN : N_RIGHT) : N_NONE);
            break;
        case SDL_MOUSEMOTION:
            if (busy()) break;
            if (!message.empty()) {
                for (int i = 0; i < 2; i++) if (confirm && inside(answerRect(i), e.motion.x, e.motion.y)) yes = i;
            } else if (emu && menu) {
                for (int i = 0; i < PAUSE_COUNT; i++)
                    if (inside(pauseRow(i), e.motion.x, e.motion.y)) { menuSel = i; slotSel = -1; }
                for (int i = 0; i < SLOTS; i++)
                    if (showsSlots() && inside(slotRect(i), e.motion.x, e.motion.y)) slotSel = i;
            } else if (settings) {
                for (int i = 0; i < OPTIONS; i++) if (inside(optionRect(i), e.motion.x, e.motion.y)) menuSel = i;
            }
            break;
        case SDL_MOUSEBUTTONUP: if (e.button.button == SDL_BUTTON_LEFT) touching = false; break;
        case SDL_MOUSEBUTTONDOWN: {
            if (e.button.button == SDL_BUTTON_LEFT && !busy()) act(false, [&] { click(e.button.x, e.button.y); });
            break;
        }
        }
    }

    void click(float x, float y) {
        if (splashStart) { splashStart = 0; return; }
        if (confirm) {
            for (int i = 0; i < 2; i++) if (inside(answerRect(i), x, y)) { answer(i); break; }
            return;
        }
        if (!message.empty()) { message.clear(); return; }
        if (editing) { // tap above or below a number to change it
            for (int i = 0; i < 2; i++) {
                if (inside(editButton(i), x, y)) { endEdit(i); return; }
                const SDL_FRect r = editRect(i);
                if (x < r.x || x >= r.x + r.w || y < r.y - 40 || y >= r.y + r.h + 40) continue;
                editField = i;
                if (y < r.y) editBy(1);
                else if (y >= r.y + r.h) editBy(-1);
            }
            return;
        }
        if (arranging) { // tap beside the game to move it that way, and the game itself to put it down
            const SDL_FRect r = cardRect(sel);
            if (inside(r, x, y)) putDown(true);
            else carry(x < r.x ? N_LEFT : N_RIGHT);
            return;
        }
        if (!emu)
            for (int i = 0; i < 2; i++)
                if (inside(tabRect(i), x, y)) {
                    if (i && !settings) openSettings();
                    else if (!i) closePage();
                    return;
                }
        if (!emu && settings) {
            for (int i = 0; i < OPTIONS; i++)
                if (inside(optionRect(i), x, y)) {
                    if (i == O_LAYOUT && x < optionRect(i).x + optionRect(i).w * .62f) { menuSel = i; setLayout(layout - 1); }
                    else optionPick(i);
                    break;
                }
        } else if (!emu && details) { // tapping turns the page
            if (pages() > 1) page = (page + 1) % pages();
            else closePage();
        } else if (emu && menu) {
            for (int i = 0; i < PAUSE_COUNT; i++) if (inside(pauseRow(i), x, y)) { slotSel = -1; menuPick(i); return; }
            for (int i = 0; i < SLOTS; i++) if (showsSlots() && inside(slotRect(i), x, y)) { slotPick(i); return; }
        } else if (emu) {
            SDL_FRect r[2];
            screenRects(r);
            touching = inside(r[1], x, y);
        } else if (int i = cardAt(x, y); i >= 0) {
            if (i == sel) launch(i); // first click selects, second starts
            else { select(i); play(SND_BROWSE); }
        }
    }

    // --- Drawing ---
    typedef std::vector<std::pair<std::string, std::string>> Hints;
    void drawHints(const Hints& hints) { // in the middle at the bottom
        float w = 36.f * (hints.size() - 1);
        for (auto& h : hints) w += ui.hintWidth(h.first, h.second);
        float x = UI::snap((UI::W - w) / 2);
        for (auto& h : hints) x = UI::snap(ui.hint(h.first, h.second, x, 662, CREAM, DARK) + 36);
    }
    void centered(const std::string& s, UI::Font f, const SDL_FRect& r, SDL_Color c, float maxW = 0) {
        ui.text(s, f, r.x + r.w / 2, r.y + (r.h - ui.textHeight(f)) / 2, c, maxW, true);
    }

    // Two overlapping screens. open: 0 is apart, 1 is in place.
    void drawLogo(float x, float y, float dot, float open = 1) {
        const float off = UI::snap((1 - open) * 40, 1) * dot;
        ui.frame({x - off, y, 9 * dot, 7 * dot}, TEAL, CREAM);
        ui.frame({x + 4 * dot + off, y + 4 * dot, 9 * dot, 7 * dot}, GOLD, DARK);
    }

    void drawTop() {
        drawLogo(middle() + 70, 26, 4);
        ui.text("Duo", UI::TITLE, middle() + 138, 26, CREAM);
        const char* names[] = {"Games", "Settings"};
        for (int i = 0; i < 2; i++) {
            const bool on = settings == (i == 1);
            const SDL_FRect r = tabRect(i);
            if (on) ui.frame(r, PANEL2, EDGE);
            centered(names[i], UI::BODY, r, on ? GOLD : FAINT);
        }
    }

    // A small diagram of a screen layout; the touch screen is the filled one.
    void drawLayoutIcon(int l, float x, float y, SDL_Color c) {
        static const SDL_FRect pic[LAYOUT_COUNT][2] = {
            {{0, 8, 22, 16}, {26, 8, 22, 16}}, {{0, 4, 32, 24}, {36, 18, 12, 10}}, {{0, 18, 12, 10}, {16, 4, 32, 24}},
            {{14, 0, 20, 14}, {14, 18, 20, 14}}, {{4, 0, 18, 32}, {26, 0, 18, 32}}};
        for (int i = 0; i < 2; i++) {
            SDL_FRect r = pic[l][i];
            r.x += x; r.y += y;
            if (i) { ui.rect(r, c); continue; }
            ui.rect({r.x, r.y, r.w, 2}, c); ui.rect({r.x, r.y + r.h - 2, r.w, 2}, c);
            ui.rect({r.x, r.y, 2, r.h}, c); ui.rect({r.x + r.w - 2, r.y, 2, r.h}, c);
        }
    }

    float slide(float shown) const { return UI::snap((1 - easeOut(shown)) * 48, UI::DOT); }

    void drawLibrary(float dt) {
        drawTop();
        if (games.empty()) {
            const SDL_FRect r{UI::W / 2 - 420, 250, 840, 170};
            ui.frame(r, PANEL, EDGE);
            ui.text("No games yet", UI::TITLE, UI::W / 2, 278, GOLD, 0, true);
            ui.text(ON_SWITCH ? "Copy .nds files to switch/duo/games on the SD card" : "Drop a .nds file here to add it", UI::BODY, UI::W / 2, 342, CREAM, 800, true);
            drawHints({{hasPad() ? "ZL+ZR" : "Esc", "Settings"}});
            return;
        }
        const float ease = 1 - std::exp(-dt * 14);
        shift -= shift * ease;
        bool made = false;
        for (int i = 0; i < (int)games.size(); i++) size[i] += ((i == sel ? 1 : SMALLER) - size[i]) * ease;
        auto card = [&](int i) {
            SDL_FRect r = cardRect(i);
            if (r.x > UI::W || r.x + r.w < 0) return;
            if (!covers[i] && !made) {
                covers[i] = ui.makeCover(games[i], (int)std::lround(coverW(i)), (int)std::lround(coverH(i)));
                made = true;
            }
            const float d = UI::DOT;
            if (i == sel) {
                if (arranging) r.y -= 20;
                if (launching) r.y -= UI::snap(24 * std::sin(std::min(1.f, (ticks() - launching) / 240.f) * 3.14159f), d);
                ui.rect({r.x + d * 2, COVER_Y + COVER_H + d * 4, r.w - d * 4, d * 2}, {12, 10, 22, 150});
                ui.frame({r.x - d * 3, r.y - d * 3, r.w + d * 6, r.h + d * 6}, arranging ? TEAL : GOLD, DARK);
            } else ui.frame({r.x - d, r.y - d, r.w + d * 2, r.h + d * 2}, DARK, DARK);
            if (covers[i]) ui.image(covers[i], r);
            if (i != sel) ui.rect({r.x, r.y, r.w, r.h}, {21, 18, 40, 90});
        };
        for (int i = 0; i < (int)games.size(); i++) if (i != sel) card(i);
        card(sel);

        const SDL_FRect p{middle() + 190, 486, 900, 146};
        ui.frame(p, PANEL, EDGE);
        const float beat = (ticks() / 400) % 2 * UI::DOT; // arrows that tick
        if (sel) ui.sprite(PIC_LEFT, p.x + 28 - beat, p.y + 60, 5, GOLD);
        if (sel + 1 < (int)games.size()) ui.sprite(PIC_RIGHT, p.x + p.w - 43 + beat, p.y + 60, 5, GOLD);
        ui.text(games[sel].title, UI::TITLE, UI::W / 2, 494, CREAM, 780, true);
        ui.text(arranging ? "Choose a new place" : playTime(), UI::BODY, UI::W / 2, 546, FAINT, 780, true);
        ui.text(std::to_string(sel + 1) + " / " + std::to_string(games.size()), UI::BODY, UI::W / 2, 580, GOLD, 0, true);
        if (arranging) drawHints({{hasPad() ? "A" : "Enter", "Put here"}, {hasPad() ? "B" : "Z", "Cancel"}});
        else {
            Hints h{{hasPad() ? "A" : "Enter", "Play"}, {hasPad() ? "X" : "S", "Details"}};
            if (games.size() > 1) h.push_back({hasPad() ? "Y" : "A", "Move"});
            h.push_back({hasPad() ? "ZL+ZR" : "Esc", "Settings"});
            drawHints(h);
        }
    }

    void drawSwitch(float x, float y, bool on) {
        ui.frame({x, y, 64, 32}, on ? TEAL : DARK, on ? CREAM : EDGE);
        ui.frame({x + (on ? 34 : 6), y + 6, 24, 20}, on ? CREAM : EDGE, on ? CREAM : EDGE);
    }
    void drawSettings() {
        drawTop();
        const float dy = slide(pageShown);
        static const char* states[] = {"Missing", "Wrong file", "Added, not recognized", "Added"};
        const std::string help[OPTIONS] = {
            "How the two screens are placed. You can also change it while playing.",
            "Off: use the built-in replacement, which works with fewer games.",
            ON_SWITCH ? "From your own DS. Copy it to switch/duo/system." : "From your own DS. Drop it on this window to add it.", "", "",
            "Off: start in the DS menu, like on a real DS.",
            asSwitch() ? "When docked. Also set the monitor's aspect ratio to Full or Wide." : "Fill the whole screen with Duo."};
        for (int i = 0; i < OPTIONS; i++) {
            SDL_FRect r = optionRect(i);
            r.y += dy;
            const bool on = i == menuSel;
            const int file = i - O_FILE1;
            const bool isFile = file >= 0 && file < SYSTEM_FILES;
            ui.frame(r, on ? PANEL2 : PANEL, on ? GOLD : PANEL);
            const float ty = r.y + (r.h - ui.textHeight(UI::BODY)) / 2, right = r.x + r.w - 24;
            SDL_Color ink = on ? CREAM : SDL_Color{222, 212, 240, 255};
            if (isFile && !useFiles) ink = {130, 118, 176, 255};
            static const char* names[] = {"Screens", "Use DS system files", "ARM9 BIOS (bios9.bin)", "ARM7 BIOS (bios7.bin)",
                                          "Firmware (firmware.bin)", "Start games directly"};
            ui.text(i == O_DISPLAY ? (asSwitch() ? "Fill a wide monitor (21:9)" : "Full screen") : names[i], UI::BODY, r.x + (isFile ? 60 : 28), ty, ink);
            if (i == O_LAYOUT) {
                if (on) ui.sprite(PIC_LEFT, right - 424, r.y + 18, 4, GOLD);
                if (on) ui.sprite(PIC_RIGHT, right - 12, r.y + 18, 4, GOLD);
                ui.text(LAYOUTS[layout], UI::BODY, right - 244, ty, ink, 330, true);
                drawLayoutIcon(layout, right - 76, r.y + 12, ink);
            } else if (isFile) {
                const std::string v = states[(int)fileState[file]];
                SDL_Color c = fileState[file] <= FileState::Wrong ? GOLD : TEAL;
                if (!useFiles) c = ink;
                ui.text(v, UI::BODY, right - ui.textWidth(v, UI::BODY), ty, c);
                ui.rect({r.x + 32, r.y + 24, 12, 8}, c);
            } else {
                const bool set = i == O_FILES ? useFiles : i == O_DIRECT ? directBoot : asSwitch() ? wideMonitor
                               : (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
                drawSwitch(right - 64, r.y + 12, set);
            }
        }
        const int file = menuSel - O_FILE1;
        ui.text(file >= 0 && file < SYSTEM_FILES ? help[O_FILE1] : help[menuSel], UI::BODY, UI::W / 2, 566 + dy, FAINT, 1100, true);
        if (asSwitch()) ui.text(soundStatus(), UI::BODY, UI::W / 2, 602 + dy, {130, 118, 176, 255}, 1100, true);
        drawHints({{hasPad() ? "A" : "Enter", "Change"}, {hasPad() ? "B" : "Z", "Back"}});
    }

    void drawDetails() {
        const float dy = slide(pageShown), x = middle() + 90, y = 96 + dy;
        const SDL_FRect p{middle() + 60, 60 + dy, 1160, 580};
        ui.frame(p, PANEL, EDGE);
        ui.frame({p.x + 12, p.y + 12, p.w - 24, 72}, PANEL2, PANEL2);
        ui.sprite(PIC_STAR, x, y - 2, 4, GOLD);
        ui.text(games[sel].title, UI::TITLE, x + 36, y - 16, CREAM, 1040);
        // The description on the left, the picture and facts on the right
        for (int i = 0; i < PAGE_LINES; i++) {
            const int l = page * PAGE_LINES + i;
            if (l < (int)about.lines.size()) ui.text(about.lines[l], UI::BODY, x, y + 74 + i * 48, CREAM);
        }
        if (about.lines.empty()) ui.text("No description.", UI::BODY, x, y + 74, FAINT);
        const float px = middle() + 890;
        SDL_FRect pic{px, y + 78, 296, 222};
        SDL_Texture* t = about.picture ? about.picture : covers[sel];
        if (!about.picture) pic.w = std::min(296.f, 250 * aspect[sel]), pic.h = pic.w / aspect[sel];
        pic.x += (296 - pic.w) / 2;
        ui.frame({pic.x - 8, pic.y - 8, pic.w + 16, pic.h + 16}, DARK, GOLD);
        if (t) ui.image(t, pic);
        float fy = pic.y + pic.h + 24;
        auto fact = [&](const std::string& s) { if (!s.empty()) { ui.text(s, UI::BODY, px + 148, fy, FAINT, 340, true); fy += 36; } };
        fact(about.publisher);
        fact(about.released.empty() ? "" : "Released: " + about.released);
        fact(about.players.empty() ? "" : "Players: " + about.players);
        fact(playTime());
        Hints h{{hasPad() ? "B" : "Z", "Back"}};
        if (pages() > 1) h.insert(h.begin(), {hasPad() ? "A" : "Enter", "Next page " + std::to_string(page + 1) + "/" + std::to_string(pages())});
        h.insert(h.begin(), {hasPad() ? "Y" : "A", "Change play time"});
        if (!editing) drawHints(h);
    }
    void drawEdit() {
        static const std::vector<const char*> up = {"...#...", "..###..", ".#####.", "#######"}, down(up.rbegin(), up.rend());
        const float m = middle();
        ui.dim();
        ui.frame({m + 388, 176, 504, 360}, PANEL, EDGE);
        ui.text("Play time", UI::TITLE, UI::W / 2, 200, CREAM, 0, true);
        for (int i = 0; i < 2; i++) {
            const SDL_FRect r = editRect(i), b = editButton(i);
            const bool on = i == editField;
            ui.frame(r, on ? EDGE : DARK, on ? GOLD : EDGE);
            ui.text(std::to_string(edited[i]), UI::TITLE, r.x + 56, r.y + 36 - ui.textHeight(UI::TITLE) / 2, CREAM, 0, true);
            ui.text(i ? "min." : "hr.", UI::BODY, r.x + 104, r.y + 36 - ui.textHeight(UI::BODY) / 2, on ? CREAM : FAINT);
            ui.sprite(up, r.x + r.w / 2 - 14, r.y - 32, 4, on ? GOLD : EDGE);
            ui.sprite(down, r.x + r.w / 2 - 14, r.y + r.h + 16, 4, on ? GOLD : EDGE);
            ui.frame(b, PANEL2, EDGE);
            ui.text(i ? "Save" : "Cancel", UI::BODY, b.x + b.w / 2, b.y + 28 - ui.textHeight(UI::BODY) / 2, i ? GOLD : CREAM, 0, true);
        }
        drawHints({{hasPad() ? "A" : "Enter", "Save"}, {hasPad() ? "B" : "Z", "Cancel"}});
    }

    void updateScreens() {
        static uint32_t buf[2][Emulator::W * Emulator::H];
        if (emu->takeFrame(buf[0], buf[1])) {
            // Upscale by a whole number first, then smooth to size: crisp and even pixels.
            for (int i = 0; i < 2; i++) {
                SDL_UpdateTexture(raw[i], nullptr, buf[i], Emulator::W * 4);
                SDL_SetRenderTarget(ren, big[i]);
                SDL_RenderCopy(ren, raw[i], nullptr, nullptr);
            }
            SDL_SetRenderTarget(ren, nullptr);
            if (wide) fitCanvas();
        }
    }
    void drawScreens() {
        SDL_FRect r[2];
        screenRects(r);
        for (int i = 0; i < 2; i++) {
            if (layout != TURNED) { ui.image(big[i], r[i]); continue; }
            SDL_FRect d{r[i].x + (r[i].w - r[i].h) / 2, r[i].y + (r[i].h - r[i].w) / 2, r[i].h, r[i].w};
            SDL_RenderCopyExF(ren, big[i], nullptr, &d, -90, nullptr, SDL_FLIP_NONE);
        }
    }
    void drawGame() {
        updateScreens();
        ui.rect({0, 0, UI::W, UI::H}, {14, 12, 26, 255});
        drawScreens();
        if (menu || leaving) drawPause();
        else if (!zooming && ticks() < tipUntil && layout != TURNED && layout != 3) drawHints({{hasPad() ? "ZL+ZR" : "Esc", "Menu"}});
    }

    void drawPause() {
        ui.dim();
        const float dy = slide(pauseShown);
        SDL_FRect p = pausePanel();
        p.y += dy;
        ui.frame({p.x + 8, p.y + 8, p.w, p.h}, {12, 10, 22, 160}, {12, 10, 22, 160});
        ui.frame(p, PANEL, EDGE);
        ui.text(playing, UI::TITLE, UI::W / 2, p.y + 18, CREAM, 860, true);
        for (int i = 0; i < PAUSE_COUNT; i++) {
            SDL_FRect r = pauseRow(i);
            r.y += dy;
            const bool on = i == menuSel;
            ui.frame(r, on ? (slotSel < 0 ? GOLD : EDGE) : PANEL2, on && slotSel < 0 ? CREAM : PANEL2);
            const SDL_Color ink = on ? DARK : CREAM;
            ui.sprite(PIC_PAUSE[i], r.x + (r.w - 40) / 2, r.y + 18, 5, ink);
            ui.text(PAUSE[i], UI::BODY, r.x + r.w / 2, r.y + 70, ink, 0, true);
        }
        for (int i = 0; i < SLOTS; i++) {
            const Slot& s = slots[i];
            SDL_FRect r = slotRect(i);
            r.y += dy;
            const bool on = i == slotSel, dead = !showsSlots() || (menuSel == P_LOAD && !s.used);
            ui.frame(r, DARK, on ? GOLD : showsSlots() ? EDGE : PANEL2);
            if (s.used) {
                const float a = dead ? .45f : 1;
                ui.image(s.pic[0], {r.x + 12, r.y + 14, 92, 69}, a);
                ui.image(s.pic[1], {r.x + 107, r.y + 14, 92, 69}, a);
                const size_t comma = s.when.find(", ");
                ui.text(s.when.substr(0, comma), UI::BODY, r.x + r.w / 2, r.y + 132, dead ? EDGE : FAINT, 196, true);
                if (comma != std::string::npos) ui.text(s.when.substr(comma + 2), UI::BODY, r.x + r.w / 2, r.y + 168, dead ? EDGE : FAINT, 0, true);
            } else ui.text("Empty", UI::BODY, r.x + r.w / 2, r.y + 34, dead ? EDGE : FAINT, 0, true);
            ui.text("Slot " + std::to_string(i + 1), UI::BODY, r.x + r.w / 2, r.y + 94, dead ? EDGE : on ? GOLD : CREAM, 0, true);
        }
        ui.text(std::string("Screens: ") + LAYOUTS[layout], UI::BODY, UI::W / 2, p.y + p.h - 54, FAINT, 860, true);
        drawHints({{hasPad() ? "A" : "Enter", "Choose"}, {hasPad() ? "X" : "S", "Screens"}, {hasPad() ? "B" : "Z", "Back"}});
    }

    void drawSplash() {
        const Uint32 t = ticks() - splashStart;
        ui.scene();
        const float open = easeOut(std::clamp(t / 550.f, 0.f, 1.f));
        drawLogo(UI::W / 2 - 104, 170, 16, open);
        if (t > 480) ui.text("Duo", UI::BIG, UI::W / 2, 392, CREAM, 0, true);
        const float left = t > SPLASH_MS - 300 ? (t - (SPLASH_MS - 300)) / 300.f : 0;
        ui.dissolve(left, NIGHT);
        if (t >= SPLASH_MS) { splashStart = 0; arriving = ticks(); }
    }

    // Wide mode draws on a wider canvas and squeezes it into the Switch's 16:9 picture. A 21:9
    // monitor that fills its screen stretches that back, so everything has its right shape there.
    void fitCanvas() {
        if (const bool now = wideMonitor && asSwitch() && hostDocked(); now != wide) {
            if (arranging) putDown(false);
            wide = now;
            UI::W = wide ? UI::WIDE : UI::NORMAL;
            SDL_RenderSetLogicalSize(ren, wide ? 0 : (int)UI::W, wide ? 0 : UI::H);
            touching = false;
            shift = 0;
        }
        if (!wide) return;
        int w, h;
        SDL_GetRendererOutputSize(ren, &w, &h);
        SDL_RenderSetViewport(ren, nullptr);
        SDL_RenderSetScale(ren, w / UI::W, h / (float)UI::H);
    }
    void draw(float dt) {
        fitCanvas();
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        ui.begin();
        if (splashStart) { drawSplash(); return; }
        pageShown = std::min(1.f, pageShown + dt * 1000 / 180);
        if (menu) pauseShown = std::min(1.f, pauseShown + dt * 1000 / 180);
        auto since = [](Uint32 start, Uint32 ms) { return std::min(1.f, (ticks() - start) / (float)ms); };
        if (emu) drawGame();
        else {
            ui.scene();
            if (settings) drawSettings();
            else if (details) { drawDetails(); if (editing) drawEdit(); }
            else drawLibrary(dt);
        }
        if (launching) {
            const Uint32 t = ticks() - launching;
            ui.dissolve(t < 100 ? 0 : std::min(1.f, (t - 100) / 270.f), NIGHT);
            if (t > 900) ui.text(std::string("Loading") + std::string((t / 300) % 4, '.'), UI::TITLE, UI::W / 2 - 90, 330, CREAM);
        } else if (leaving) ui.dissolve(since(leaving, FADE_MS - 40), NIGHT);
        else if (zooming) {
            const float t = since(zooming, ZOOM_MS);
            ui.dissolve(1 - t, NIGHT);
            if (t >= 1) { zooming = 0; tipUntil = ticks() + 4000; }
        } else if (arriving) {
            const float t = since(arriving, ZOOM_MS);
            ui.dissolve(1 - t, NIGHT);
            if (t >= 1) arriving = 0;
        }
        if (!message.empty()) {
            ui.dim();
            const float x = UI::W / 2;
            ui.frame({x - 460, 236, 920, 248}, PANEL, GOLD);
            const size_t nl = message.find('\n');
            ui.text(message.substr(0, nl), UI::BODY, x, nl == std::string::npos ? 300 : 278, CREAM, 880, true);
            if (nl != std::string::npos) ui.text(message.substr(nl + 1), UI::BODY, x, 322, CREAM, 880, true);
            for (int i = 0; i < 2; i++) {
                const bool one = !confirm, on = one || i == yes;
                if (one && i) break;
                SDL_FRect a = answerRect(i);
                if (one) a.x = x - a.w / 2;
                ui.frame(a, on ? GOLD : PANEL2, on ? CREAM : EDGE);
                centered(one ? "OK" : i ? "Yes" : "No", UI::BODY, a, on ? DARK : CREAM);
            }
        }
    }
};

static bool screenshot(SDL_Renderer* ren, const char* path) {
    int w, h;
    SDL_GetRendererOutputSize(ren, &w, &h);
    SDL_RenderSetLogicalSize(ren, 0, 0);
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    bool ok = s && !SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch) && !SDL_SaveBMP(s, path);
    SDL_FreeSurface(s);
    if (UI::W == UI::NORMAL) SDL_RenderSetLogicalSize(ren, (int)UI::W, UI::H);
    return ok;
}

int main(int argc, char** argv) {
    App app;
    hostInit(); // a problem here is shown when a game is started
    std::string base = hostFolder();
    // Development options: --hidden, --size WxH, --games DIR, --system DIR, --free-bios, --drop FILE, --rom N, --display NAME, --layout N, --menu, --shot FILE --after MS,
    // --nav KEYS (library input after the splash, one per 200 ms: U D L R O=ok B=back X=details M=menu Y=move,
    // anything else waits),
    // --film DIR --film-at MS (saves 24 frames, 33 ms apart, to check transitions),
    // --press KEYMASK@MS and --touch X,Y@MS (repeatable, each held for 150 ms)
    struct Step { uint32_t keys; int x, y; Uint32 at; };
    std::vector<Step> script;
    const char *shot = nullptr, *film = nullptr;
    int filmFrom = 0, filmed = 0;
    std::string navKeys;
    Uint32 navAt = 600;
    std::vector<std::string> drops;
    std::string display;
    int after = 1500, autoRom = -1, winW = (int)UI::NORMAL, winH = UI::H;
    bool autoMenu = false, hidden = false;
    app.gamesDir = base + "/games";
    app.systemDir = base + "/system";
    app.loadSettings();
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : "";
        if (a == "--menu") autoMenu = true;
        else if (a == "--hidden") hidden = true;
        else if (a == "--nav") { navKeys = v; i++; }
        else if (a == "--system") { app.systemDir = v; app.loadSettings(); i++; }
        else if (a == "--free-bios") app.useFiles = false;
        else if (a == "--drop") { drops.push_back(v); i++; }
        else if (a == "--nav-at") { navAt = atoi(v); i++; }
        else if (a == "--games") { app.gamesDir = v; i++; }
        else if (a == "--size") { sscanf(v, "%dx%d", &winW, &winH); i++; }
        else if (a == "--display") { display = v; i++; }
        else if (a == "--rom") { autoRom = atoi(v); i++; }
        else if (a == "--layout") { app.layout = std::clamp(atoi(v), 0, LAYOUT_COUNT - 1); i++; }
        else if (a == "--press") {
            Step s{0, -1, -1, 0};
            if (sscanf(v, "%u@%u", &s.keys, &s.at) == 2) script.push_back(s);
            i++;
        } else if (a == "--touch") {
            Step s{0, 0, 0, 0};
            if (sscanf(v, "%d,%d@%u", &s.x, &s.y, &s.at) == 3) script.push_back(s);
            i++;
        }
        else if (a == "--shot") { shot = v; i++; }
        else if (a == "--film") { film = v; i++; }
        else if (a == "--film-at") { filmFrom = atoi(v); i++; }
        else if (a == "--after") { after = atoi(v); i++; }
    }
    std::error_code ec;
    fs::create_directories(app.gamesDir, ec);

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
    if (ON_SWITCH) SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0"); // pollTouch does this
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    auto fail = [](const char* what) {
        std::string m = std::string(what) + "\n" + SDL_GetError();
        fprintf(stderr, "%s\n", m.c_str());
        if (ON_SWITCH) hostExit();
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Duo", m.c_str(), nullptr);
        return 1;
    };
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | (ON_SWITCH ? 0 : SDL_INIT_GAMECONTROLLER))) return fail("Couldn't start SDL.");
    int screen = 0;
    for (int i = 0; !display.empty() && i < SDL_GetNumVideoDisplays(); i++)
        if (const char* n = SDL_GetDisplayName(i); n && strstr(n, display.c_str())) screen = i;
    app.win = SDL_CreateWindow("Duo", SDL_WINDOWPOS_CENTERED_DISPLAY(screen), SDL_WINDOWPOS_CENTERED_DISPLAY(screen), winW, winH,
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (hidden ? SDL_WINDOW_HIDDEN : 0));
    if (!app.win) return fail("Couldn't open a window.");
    app.ren = SDL_CreateRenderer(app.win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC | SDL_RENDERER_TARGETTEXTURE);
    if (!app.ren) app.ren = SDL_CreateRenderer(app.win, -1, SDL_RENDERER_TARGETTEXTURE); // without a graphics card
    if (!app.ren) return fail("Couldn't start graphics.");
    SDL_RenderSetLogicalSize(app.ren, (int)UI::W, UI::H);
    if (!app.ui.init(app.ren, hostAssets())) return fail("Couldn't load the fonts.");
    for (int i = 0; i < 2; i++) {
        app.raw[i] = SDL_CreateTexture(app.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, Emulator::W, Emulator::H);
        app.big[i] = SDL_CreateTexture(app.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, Emulator::W * 4, Emulator::H * 4);
        SDL_SetTextureScaleMode(app.raw[i], SDL_ScaleModeNearest);
        SDL_SetTextureBlendMode(app.raw[i], SDL_BLENDMODE_NONE);
        SDL_SetTextureBlendMode(app.big[i], SDL_BLENDMODE_BLEND); // to fade; the pictures are opaque
    }
    app.rescan();
    app.loadPlayed();
    soundOpen();
    loadSounds(app.systemDir);
    if (autoRom < 0 && navKeys.empty()) {
        playSound(SND_LAUNCH);
        app.splashStart = std::max(1u, SDL_GetTicks());
    }
    if (hostLowMemory()) app.message = "To play larger games, open Duo another way:\nhold R while opening any Switch game, then pick Duo.";
    app.checkFiles();
    for (auto& d : drops) app.addDropped(d);
    if (autoRom >= 0) app.launch(autoRom);

    Uint32 began = SDL_GetTicks();
    size_t navDone = 0;
    float frameTime = 0;
    Uint64 last = SDL_GetPerformanceCounter();
    while (app.running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) if (!shot || e.type == SDL_QUIT) app.event(e);
        padPoll();
        app.pollPad();
        app.pollTouch();
        hostBoost((app.emu && !app.menu) || app.launching);
        if (app.emu && app.emu->finished() && !app.leaving) app.closeGame();
        if (app.emu && !app.menu) app.sendInput();
        if (app.emu && !app.menu && !app.zooming) {
            static double unsaved = 0; // now and then, in case the app doesn't get to close properly
            app.played[app.playingName] += frameTime;
            if ((unsaved += frameTime) > 60) { unsaved = 0; app.savePlayed(); }
        }

        Uint64 now = SDL_GetPerformanceCounter();
        float dt = std::min(.1f, (now - last) / (float)SDL_GetPerformanceFrequency());
        last = now;
        frameTime = dt;
        Uint32 t = SDL_GetTicks() - began;
        if (!navKeys.empty() && t > navAt + navDone * 200 && navDone < navKeys.size()) {
            const char* names = "UDLROBXMY";
            const Nav navs[] = {N_UP, N_DOWN, N_LEFT, N_RIGHT, N_OK, N_BACK, N_DETAILS, N_MENU, N_MOVE};
            if (const char* c = strchr(names, navKeys[navDone++])) app.nav(navs[c - names]);
        }
        if (autoMenu && app.emu && !app.menu && !app.zooming && t + 300 > (Uint32)after) app.openMenu();
        if (!script.empty() && app.emu && !app.menu) {
            uint32_t keys = 0;
            int x = -1, y = 0;
            for (auto& s : script)
                if (t >= s.at && t < s.at + 150) { keys |= s.keys; if (s.x >= 0) { x = s.x; y = s.y; } }
            app.emu->setInput(keys, x >= 0, std::max(x, 0), y);
        }
        app.finishLaunching();
        app.finishLeaving();
        const bool filming = film && t >= (Uint32)filmFrom;
        if (filming) { filmClock += 33; dt = .033f; }
        app.draw(dt);
        if (filming && filmed < 24) {
            char name[16];
            snprintf(name, sizeof name, "/%02d.bmp", filmed++ % 100);
            screenshot(app.ren, (std::string(film) + name).c_str());
        }
        if (film && !filming) filmClock = std::max(1u, SDL_GetTicks());
        if (shot && t >= (Uint32)after) {
            if (app.emu) printf("%.2f fps\n", app.emu->frames() * 1000.0 / t);
            printf("screenshot %s\n", screenshot(app.ren, shot) ? "ok" : "failed");
            break;
        }
        SDL_RenderPresent(app.ren);
        if (SDL_GetWindowFlags(app.win) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) SDL_Delay(50);
    }

    app.endLoader();
    app.loading.reset();
    app.emu.reset(); // writes the save before anything else goes away
    app.savePlayed();
    if (app.about.picture) SDL_DestroyTexture(app.about.picture);
    soundClose();
    for (auto* t : app.covers) SDL_DestroyTexture(t);
    for (auto& s : app.slots) for (auto* t : s.pic) if (t) SDL_DestroyTexture(t);
    app.ui.shutdown();
    SDL_DestroyRenderer(app.ren);
    SDL_DestroyWindow(app.win);
    SDL_Quit();
    hostExit();
    return 0;
}
