#pragma once
#include <SDL.h>
#include <SDL_ttf.h>
#include <map>
#include <string>
#include <vector>

#include "library.h"

// Pixel art drawing on a virtual 1280x720 canvas (1720x720 in wide mode). One pixel of the art is
// PX canvas units for text and DOT for frames, pictures and the background.
class UI {
public:
    static constexpr int H = 720, SS = 2;
    static constexpr float NORMAL = 1280, WIDE = 1720; // 16:9, and 21:9 for a monitor that stretches the picture
    static constexpr float PX = 2, DOT = 4;
    static inline float W = NORMAL;
    enum Font { BODY, TITLE, BIG, FONT_COUNT };

    bool init(SDL_Renderer* r, const std::string& assetDir);
    void shutdown();
    // Call at the start of a frame: pixels stay hard when they cover whole screen pixels, else their edges are smoothed.
    void begin();

    static float snap(float v, float to = PX) { return SDL_roundf(v / to) * to; }
    void rect(SDL_FRect r, SDL_Color c);
    void frame(SDL_FRect r, SDL_Color fill, SDL_Color edge); // a box with stepped corners
    void image(SDL_Texture* t, SDL_FRect r, float alpha = 1);
    // Rows of characters, one per pixel: '#' is the ink and '.' is empty.
    void sprite(const std::vector<const char*>& rows, float x, float y, float dot, SDL_Color c);

    float textWidth(const std::string& s, Font f);
    float textHeight(Font f);
    // Draws with y as the top edge. Text wider than maxW is cut with an ellipsis.
    void text(const std::string& s, Font f, float x, float y, SDL_Color c, float maxW = 0, bool center = false);
    // A square key followed by a label.
    float hintWidth(const std::string& key, const std::string& label);
    float hint(const std::string& key, const std::string& label, float x, float y, SDL_Color ink, SDL_Color bg);

    void scene();                             // the night sky behind the menus
    void dim();                               // darkens every other pixel
    void dissolve(float amount, SDL_Color c); // 0 shows everything, 1 covers it, block by block

    // <game>.png/.jpg if present, else a card made from the game's own icon.
    SDL_Texture* makeCover(const Game& g, int w, int h);
    static std::string findArt(const Game& g, float& aspect); // the box art's path and shape; empty if there is none
    SDL_Texture* loadImage(const std::string& path);          // null if missing or unreadable

private:
    struct Text { SDL_Texture* t; float w, h; Uint32 used; };
    SDL_Surface* pixels(const std::string& s, Font f); // one surface pixel per font pixel
    SDL_Texture* upload(const std::vector<Uint32>& px, int w, int h);
    void clearTexts();

    SDL_Renderer* ren = nullptr;
    TTF_Font *fonts[FONT_COUNT] = {}, *other = nullptr; // other: for letters the first ones don't have
    std::map<std::string, Text> texts;
    SDL_Texture *sky = nullptr, *veil = nullptr;
    bool soft = false;
};
