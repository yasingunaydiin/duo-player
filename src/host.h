#pragma once
// What differs between the Mac and the Switch, besides the drawing and emulation.
#include <ctime>
#include <functional>
#include <string>
#include <vector>

#ifdef __SWITCH__
constexpr bool ON_SWITCH = true;
#else
constexpr bool ON_SWITCH = false;
#endif

bool hostInit();                    // false if the emulator can't run; see hostProblem()
void hostExit();
const char* hostProblem();
// The Switch user who's playing: their name and their picture as a JPEG file. False if unknown.
bool hostUser(std::string& name, std::vector<unsigned char>& picture);
bool hostLowMemory();               // opened from the Switch's Album, which leaves little memory
std::string hostFolder();           // holds the games and system folders
std::string hostAssets();           // holds the fonts
tm localTime(time_t t);

// Threads with enough stack, placed on their own processor core on the Switch.
enum Core { CORE_UI, CORE_GAME, CORE_VIDEO };
struct HostThread;
HostThread* threadStart(std::function<void()> fn, Core core);
void threadJoin(HostThread* t);     // waits for it to end, once
void threadFree(HostThread* t);     // joins if needed

// The Switch's own controllers, reported by button position like SDL's.
void padPoll();
bool padButton(int sdlButton);
int padAxis(int sdlAxis);
bool hostDocked();                  // the Switch shows its picture on a TV or monitor
bool hostTouch(float& x, float& y);  // a finger on the Switch's screen, in 1280x720

int hostClock();                    // processor speed in MHz, 0 if unknown
void hostBoost(bool on);            // faster processor while a game runs; call regularly
