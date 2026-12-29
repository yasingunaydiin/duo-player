#include "host.h"
#include <SDL.h>
#include <thread>

bool hostInit() { return true; }
void hostExit() {}
const char* hostProblem() { return ""; }
bool hostUser(std::string&, std::vector<unsigned char>&) { return false; }
bool hostLowMemory() { return false; }
std::string hostFolder() { // the folder Duo.exe is in, so everything stays together
    static const std::string folder = [] {
        char* bp = SDL_GetBasePath();
        std::string s = bp ? bp : "./";
        SDL_free(bp);
        for (char& c : s) if (c == '\\') c = '/';
        while (s.size() > 1 && s.back() == '/') s.pop_back();
        return s;
    }();
    return folder;
}
std::string hostAssets() { return hostFolder() + "/assets/"; }
tm localTime(time_t t) { return *localtime(&t); }

struct HostThread { std::thread t; };
HostThread* threadStart(std::function<void()> fn, Core) { return new HostThread{std::thread(std::move(fn))}; }
void threadJoin(HostThread* t) { if (t->t.joinable()) t->t.join(); }
void threadFree(HostThread* t) { threadJoin(t); delete t; }

void padPoll() {}
bool padButton(int) { return false; }
int padAxis(int) { return 0; }
bool hostDocked() { return true; }
bool hostTouch(float&, float&) { return false; }
void hostBoost(bool) {}
int hostClock() { return 0; }
