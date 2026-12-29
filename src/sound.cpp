#include "sound.h"
#include "host.h"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

typedef std::vector<int16_t> Samples; // stereo pairs

static SDL_AudioDeviceID device = 0;
static std::mutex openLock, mixLock;
static Samples sounds[SOUND_COUNT];
static struct Voice { int sound = -1; size_t at = 0; } voices[6];
static Samples game;            // a ring buffer
static size_t gameAt = 0, gameSize = 0;
static std::atomic<Uint32> lastMix{0}; // when the device last asked for sound
static int found = 0;                  // sound files loaded

static void mix(void*, Uint8* stream, int bytes) {
    lastMix = SDL_GetTicks();
    std::lock_guard<std::mutex> l(mixLock);
    auto* out = (int16_t*)stream;
    size_t n = bytes / sizeof *out, fromGame = std::min(n, gameSize);
    for (size_t i = 0; i < fromGame; i++) {
        out[i] = game[gameAt];
        if (++gameAt == game.size()) gameAt = 0;
    }
    gameSize -= fromGame;
    std::fill(out + fromGame, out + n, 0);
    for (auto& v : voices) {
        if (v.sound < 0) continue;
        const Samples& s = sounds[v.sound];
        size_t m = std::min(n, s.size() - v.at);
        for (size_t i = 0; i < m; i++) out[i] = (int16_t)std::clamp(out[i] + s[v.at + i], -32768, 32767);
        v.at += m;
        if (v.at == s.size()) v.sound = -1;
    }
}

bool soundOpen() {
    std::lock_guard<std::mutex> l(openLock);
    if (device && SDL_GetAudioDeviceStatus(device) == SDL_AUDIO_STOPPED) { // unplugged
        SDL_CloseAudioDevice(device);
        device = 0;
    }
    if (device) return true;
    if (!ON_SWITCH && !SDL_GetNumAudioDevices(0)) return false; // Windows would keep trying for seconds
    SDL_AudioSpec want{};
    want.freq = SOUND_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = ON_SWITCH ? 1024 : 512;
    want.callback = mix;
    device = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (device) SDL_PauseAudioDevice(device, 0);
    else fprintf(stderr, "No sound: %s\n", SDL_GetError());
    return device;
}

void soundClose() {
    std::lock_guard<std::mutex> l(openLock);
    if (device) SDL_CloseAudioDevice(device);
    device = 0;
}

void gameSoundQueue(const int16_t* samples, uint32_t bytes) {
    std::lock_guard<std::mutex> l(mixLock);
    if (game.empty()) game.resize(SOUND_RATE * 2); // a second, far more than is ever queued
    size_t n = std::min<size_t>(bytes / sizeof *samples, game.size() - gameSize);
    size_t to = (gameAt + gameSize) % game.size();
    for (size_t i = 0; i < n; i++) {
        game[to] = samples[i];
        if (++to == game.size()) to = 0;
    }
    gameSize += n;
}
uint32_t gameSoundQueued() {
    std::lock_guard<std::mutex> l(mixLock);
    return (uint32_t)(gameSize * sizeof(int16_t));
}
void gameSoundClear() {
    std::lock_guard<std::mutex> l(mixLock);
    gameSize = 0;
}

void playSound(Sound s) {
    std::lock_guard<std::mutex> l(mixLock);
    if (sounds[s].empty()) return;
    Voice* v = std::find_if(std::begin(voices), std::end(voices), [](Voice& x) { return x.sound < 0; });
    if (v == std::end(voices)) v = std::max_element(std::begin(voices), std::end(voices), [](Voice& a, Voice& b) { return a.at < b.at; });
    *v = {s, 0};
}

static Samples loadWav(const std::string& path) {
    SDL_AudioSpec spec{};
    Uint8* data = nullptr;
    Uint32 bytes = 0;
    Samples out;
    if (!SDL_LoadWAV(path.c_str(), &spec, &data, &bytes)) return out;
    SDL_AudioCVT cvt;
    if (SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_S16SYS, 2, SOUND_RATE) >= 0) {
        std::vector<Uint8> buf((size_t)bytes * std::max(1, cvt.len_mult));
        memcpy(buf.data(), data, bytes);
        cvt.buf = buf.data();
        cvt.len = (int)bytes;
        cvt.len_cvt = (int)bytes;
        if (!cvt.needed || !SDL_ConvertAudio(&cvt)) {
            out.resize(cvt.len_cvt / 4 * 2);
            memcpy(out.data(), buf.data(), out.size() * 2);
        }
    }
    SDL_FreeWAV(data);
    return out;
}

// A plain tone that slides from one pitch to another while it fades.
static void addTone(Samples& out, double at, double from, double to, double length, double loud) {
    const size_t begin = (size_t)(at * SOUND_RATE), n = (size_t)(length * SOUND_RATE);
    if (out.size() < (begin + n) * 2) out.resize((begin + n) * 2);
    double phase = 0;
    for (size_t i = 0; i < n; i++) {
        const double x = (double)i / n;
        phase += (from + (to - from) * x) / SOUND_RATE;
        const double v = std::sin(2 * 3.14159265358979 * phase) * (1 - x) * (1 - x) * std::min(1., i / 96.) * loud * 32767;
        for (int c = 0; c < 2; c++) out[(begin + i) * 2 + c] = (int16_t)std::clamp(out[(begin + i) * 2 + c] + v, -32768., 32767.);
    }
}
#include "chime.h"
static Samples builtIn(int sound) {
    Samples s;
    switch (sound) {
    case SND_LAUNCH: return launchChime();
    case SND_OPEN: addTone(s, 0, 523, 523, .25, .12); addTone(s, .07, 659, 659, .25, .12); addTone(s, .14, 784, 784, .4, .12); break;
    case SND_MOVE: case SND_BROWSE: addTone(s, 0, 1500, 1500, .035, .2); break;
    case SND_SELECT: addTone(s, 0, 2000, 2000, .05, .22); break;
    case SND_LEAVE: addTone(s, 0, 1600, 1600, .06, .2); addTone(s, .08, 1070, 1070, .1, .2); break;
    case SND_START: addTone(s, 0, 1047, 1047, .3, .15); addTone(s, .06, 1568, 1568, .6, .15); break;
    case SND_PICK: addTone(s, 0, 300, 900, .16, .2); break;
    case SND_CARRY: addTone(s, 0, 1200, 1000, .05, .2); break;
    case SND_DROP: addTone(s, 0, 900, 300, .16, .2); break;
    }
    return s;
}

void loadSounds(const std::string& systemDir) {
    static const char* files[] = {"open", "move", "select", "leave", "start", "browse", "pick", "carry", "drop"};
    const std::string base = systemDir + "/..";
    const std::string places[] = {systemDir + "/sounds/", base + "/sounds/", systemDir + "/", base + "/For Switch/system/sounds/", base + "/system/system/sounds/"};
    Samples loaded[SOUND_COUNT];
    loaded[SND_LAUNCH] = loadWav(systemDir + "/launch.wav");
    int n = 0;
    for (int i = SND_OPEN; i < SOUND_COUNT; i++) {
        for (auto& p : places)
            if (loaded[i].empty()) loaded[i] = loadWav(p + files[i - SND_OPEN] + ".wav");
        if (!loaded[i].empty()) n++;
        else fprintf(stderr, "Sound file missing or unreadable: %s%s.wav\n", places[0].c_str(), files[i - SND_OPEN]);
    }
    for (int i = 0; i < SOUND_COUNT; i++) if (loaded[i].empty()) loaded[i] = builtIn(i);
    fprintf(stderr, "Menu sounds: %d of %d files, audio device %s\n", n, SOUND_COUNT - 1, device ? "open" : "not open");
    std::lock_guard<std::mutex> l(mixLock);
    found = n;
    for (auto& v : voices) v.sound = -1;
    for (int i = 0; i < SOUND_COUNT; i++) sounds[i] = std::move(loaded[i]);
}

std::string soundStatus() {
    std::string s = "Menu sounds: " + std::to_string(found) + " of " + std::to_string(SOUND_COUNT - 1) + " files found. Audio ";
    return s + (!device ? "couldn't start." : SDL_GetTicks() - lastMix > 1000 ? "has stopped." : "is running.");
}
