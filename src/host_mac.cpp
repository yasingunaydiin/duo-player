#include "host.h"
#include "folder.h"
#include <cstdio>
#include <SDL.h>
#include <cstdlib>
#include <thread>

bool hostInit() { return true; }
void hostExit() {}
const char* hostProblem() { return ""; }
bool hostUser(std::string& name, std::vector<unsigned char>& picture) { // only for testing
    const char *n = getenv("DUO_USER"), *p = getenv("DUO_PICTURE");
    if (n) name = n;
    if (FILE* f = p ? fopen(p, "rb") : nullptr) {
        for (int c; (c = fgetc(f)) != EOF;) picture.push_back((unsigned char)c);
        fclose(f);
    }
    return n || p;
}
bool hostLowMemory() { return getenv("DUO_LOW_MEMORY"); } // to see the Switch's message
std::string hostFolder() {
    const char* home = getenv("HOME");
    return std::string(home ? home : ".") + MAC_FOLDER;
}
std::string hostAssets() {
    char* bp = SDL_GetBasePath(); // Contents/Resources inside a .app bundle
    std::string s = bp ? bp : "";
    SDL_free(bp);
    return s;
}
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
