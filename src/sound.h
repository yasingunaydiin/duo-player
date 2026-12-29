#pragma once
// One audio device for everything: the running game's sound with the menu sounds mixed in.
// The Switch allows a single open device, so they have to share it.
#include <cstdint>
#include <string>

enum Sound { SND_LAUNCH, SND_OPEN, SND_MOVE, SND_SELECT, SND_LEAVE, SND_START,
             SND_BROWSE, SND_PICK, SND_CARRY, SND_DROP, SOUND_COUNT };

static constexpr int SOUND_RATE = 48000;

bool soundOpen();                                 // opens the device if needed; false if there is none
void soundClose();
// launch.wav and sounds/*.wav, also looked for in other likely places. Missing ones get a simple built-in sound.
void loadSounds(const std::string& systemDir);
std::string soundStatus();                        // for the settings screen
void playSound(Sound s);

// The game's sound: 16-bit stereo at SOUND_RATE. Sizes are in bytes.
void gameSoundQueue(const int16_t* samples, uint32_t bytes);
uint32_t gameSoundQueued();
void gameSoundClear();
