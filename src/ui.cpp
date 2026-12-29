#include "ui.h"

#include <algorithm>
#include <cmath>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "stb_image.h"
#pragma clang diagnostic pop

// Each font is opened at a size where its own pixels are `step` wide, so they can be read back exactly.
static const struct { const char* file; int size, step; float dot; } FONTS[UI::FONT_COUNT] = {
    {"jersey10.ttf", 56, 3, 2}, {"jersey15.ttf", 27, 1, 2}, {"jersey10.ttf", 56, 3, 8}};

bool UI::init(SDL_Renderer* r, const std::string& dir) {
    ren = r;
    if (TTF_Init()) return false;
    for (int i = 0; i < FONT_COUNT; i++) {
        if (!(fonts[i] = TTF_OpenFont((dir + FONTS[i].file).c_str(), FONTS[i].size))) return false;
        TTF_SetFontHinting(fonts[i], TTF_HINTING_NONE);
    }
    if (!(other = TTF_OpenFont((dir + "dotgothic16.ttf").c_str(), 16))) return false;
    TTF_SetFontHinting(other, TTF_HINTING_NONE);
    return true;
}

void UI::clearTexts() {
    for (auto& t : texts) SDL_DestroyTexture(t.second.t);
    texts.clear();
}

void UI::shutdown() {
    clearTexts();
    for (auto** t : {&sky, &veil}) if (*t) { SDL_DestroyTexture(*t); *t = nullptr; }
    for (auto& f : fonts) if (f) { TTF_CloseFont(f); f = nullptr; }
    if (other) { TTF_CloseFont(other); other = nullptr; }
    TTF_Quit();
}

void UI::begin() {
    float kx, ky;
    SDL_RenderGetScale(ren, &kx, &ky);
    auto whole = [](float v) { return std::abs(v - std::round(v)) < .01f; };
    const bool now = !whole(kx * PX) || !whole(ky * PX);
    if (now != soft) clearTexts();
    soft = now;
}

SDL_Texture* UI::upload(const std::vector<Uint32>& px, int w, int h) {
    SDL_Texture* t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) return nullptr;
    SDL_UpdateTexture(t, nullptr, px.data(), w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

// --- Shapes ---
void UI::rect(SDL_FRect r, SDL_Color c) {
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a);
    SDL_RenderFillRectF(ren, &r);
}

void UI::frame(SDL_FRect r, SDL_Color fill, SDL_Color edge) {
    const float d = DOT;
    r = {snap(r.x), snap(r.y), snap(r.w), snap(r.h)};
    rect({r.x + d, r.y + d, r.w - d * 2, r.h - d * 2}, fill);
    rect({r.x + d, r.y, r.w - d * 2, d}, edge);
    rect({r.x + d, r.y + r.h - d, r.w - d * 2, d}, edge);
    rect({r.x, r.y + d, d, r.h - d * 2}, edge);
    rect({r.x + r.w - d, r.y + d, d, r.h - d * 2}, edge);
}

void UI::image(SDL_Texture* t, SDL_FRect r, float alpha) {
    SDL_SetTextureAlphaMod(t, (Uint8)std::lround(std::clamp(alpha, 0.f, 1.f) * 255));
    SDL_RenderCopyF(ren, t, nullptr, &r);
    SDL_SetTextureAlphaMod(t, 255);
}

void UI::sprite(const std::vector<const char*>& rows, float x, float y, float dot, SDL_Color c) {
    for (size_t j = 0; j < rows.size(); j++)
        for (int i = 0; rows[j][i];) { // a run of pixels at a time
            int n = 1;
            if (rows[j][i] == '#') {
                while (rows[j][i + n] == '#') n++;
                rect({x + i * dot, y + j * dot, n * dot, dot}, c);
            }
            i += n;
        }
}

// --- Text ---
static bool hasAll(TTF_Font* f, const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = s[i];
        const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        Uint32 code = n == 1 ? c : c & (0xFF >> (n + 1));
        for (int k = 1; k < n && i + k < s.size(); k++) code = code << 6 | (s[i + k] & 0x3F);
        if (!TTF_GlyphIsProvided32(f, code)) return false;
        i += n;
    }
    return true;
}
SDL_Surface* UI::pixels(const std::string& s, Font f) {
    const bool own = hasAll(fonts[f], s);
    const int step = own ? FONTS[f].step : 1;
    SDL_Surface* drawn = TTF_RenderUTF8_Blended(own ? fonts[f] : other, s.c_str(), {255, 255, 255, 255});
    if (!drawn) return nullptr;
    const int w = (drawn->w + step - 1) / step, h = drawn->h / step;
    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int u = std::min(x * step + step / 2, drawn->w - 1), v = y * step + step / 2;
            const Uint32 p = ((Uint32*)((Uint8*)drawn->pixels + v * drawn->pitch))[u];
            ((Uint32*)((Uint8*)out->pixels + y * out->pitch))[x] = p >> 24 >= 112 ? 0xFFFFFFFF : 0x00FFFFFF;
        }
    SDL_FreeSurface(drawn);
    return out;
}
float UI::textWidth(const std::string& s, Font f) {
    const bool own = hasAll(fonts[f], s);
    int w = 0;
    TTF_SizeUTF8(own ? fonts[f] : other, s.c_str(), &w, nullptr);
    return (float)w / (own ? FONTS[f].step : 1) * FONTS[f].dot;
}
float UI::textHeight(Font f) { return (float)(TTF_FontHeight(fonts[f]) / FONTS[f].step) * FONTS[f].dot; }

void UI::text(const std::string& str, Font f, float x, float y, SDL_Color c, float maxW, bool center) {
    if (str.empty()) return;
    std::string key = std::to_string(f) + "|" + std::to_string((int)maxW) + "|" + str;
    auto it = texts.find(key);
    if (it == texts.end()) {
        std::string s = str;
        if (maxW > 0 && textWidth(s, f) > maxW) {
            while (!s.empty() && textWidth(s + "...", f) > maxW) {
                while (s.size() > 1 && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();
                s.pop_back();
            }
            s += "...";
        }
        SDL_Surface* surf = pixels(s, f);
        if (!surf) return;
        Text t{nullptr, surf->w * FONTS[f].dot, surf->h * FONTS[f].dot, 0};
        if (soft) { // enlarged first, so that only the edges get smoothed
            SDL_Surface* big = SDL_CreateRGBSurfaceWithFormat(0, surf->w * 4, surf->h * 4, 32, SDL_PIXELFORMAT_ARGB8888);
            SDL_SetSurfaceBlendMode(surf, SDL_BLENDMODE_NONE);
            SDL_BlitScaled(surf, nullptr, big, nullptr);
            SDL_FreeSurface(surf);
            surf = big;
        }
        t.t = SDL_CreateTextureFromSurface(ren, surf);
        SDL_FreeSurface(surf);
        if (!t.t) return;
        SDL_SetTextureBlendMode(t.t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t.t, soft ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
        if (texts.size() > 300) { // drop everything not drawn in the last second
            Uint32 now = SDL_GetTicks();
            for (auto i = texts.begin(); i != texts.end();)
                if (now - i->second.used > 1000) { SDL_DestroyTexture(i->second.t); i = texts.erase(i); }
                else ++i;
        }
        it = texts.emplace(key, t).first;
    }
    Text& t = it->second;
    t.used = SDL_GetTicks();
    SDL_SetTextureColorMod(t.t, c.r, c.g, c.b);
    image(t.t, {snap(center ? x - t.w / 2 : x), snap(y), t.w, t.h}, c.a / 255.f);
}

float UI::hintWidth(const std::string& key, const std::string& label) {
    return std::max(36.f, textWidth(key, BODY) + 20) + 10 + textWidth(label, BODY);
}
float UI::hint(const std::string& key, const std::string& label, float x, float y, SDL_Color ink, SDL_Color bg) {
    const float w = snap(std::max(36.f, textWidth(key, BODY) + 20)), up = textHeight(BODY) / 2;
    SDL_Color low = ink; // the key's lower edge
    low.r = low.r * 6 / 10; low.g = low.g * 6 / 10; low.b = low.b * 6 / 10;
    frame({x, y, w, 40}, low, low);
    frame({x, y, w, 34}, ink, ink);
    text(key, BODY, x + w / 2 + 1, y + 17 - up, bg, 0, true);
    text(label, BODY, x + w + 10, y + 18 - up, ink);
    return x + w + 10 + textWidth(label, BODY);
}

// --- Backgrounds ---
static float bayer(int x, int y) { // an 8x8 order in which pixels light up, 0..1
    int v = 0;
    for (int bit = 0, k = 4; bit < 3; bit++, k >>= 1) {
        const int a = (x & k) != 0, b = (y & k) != 0;
        v |= ((a ^ b) << 1 | b) << (bit * 2);
    }
    return (v + .5f) / 64;
}

void UI::scene() {
    const int w = (int)(W / DOT), h = (int)(H / DOT);
    int had = 0;
    if (sky) SDL_QueryTexture(sky, nullptr, nullptr, &had, nullptr);
    if (had != w) {
        if (sky) SDL_DestroyTexture(sky);
        static const Uint32 night[] = {0xFF151228, 0xFF1B1736, 0xFF241D47, 0xFF30265A, 0xFF40306C};
        std::vector<Uint32> px((size_t)w * h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const float t = std::clamp((float)y / 150, 0.f, .999f) * 4;
                Uint32 c = night[(int)t + (t - (int)t > bayer(x, y))];
                const Uint32 n = (x * 73856093u ^ y * 19349663u) * 2654435761u >> 16;
                if (y < 118 && n % 331 == 0) c = n % 3 ? 0xFF6F62A8 : 0xFFD9CFF5; // stars
                // Two rows of hills
                const float far = 146 + 7 * std::sin(x * .021f + 1) + 4 * std::sin(x * .057f), near = 160 + 6 * std::sin(x * .03f + 4) + 3 * std::sin(x * .083f);
                if (y > far) c = y - far < 1.5f ? 0xFF2F5A78 : bayer(x, y) < (y - far) / 40 ? 0xFF1D2F4C : 0xFF234260;
                if (y > near) c = y - near < 1.5f ? 0xFF1F6B70 : bayer(x, y) < (y - near) / 26 ? 0xFF10202F : 0xFF143844;
                px[(size_t)y * w + x] = c;
            }
        sky = upload(px, w, h);
        SDL_SetTextureScaleMode(sky, SDL_ScaleModeNearest);
    }
    image(sky, {0, 0, W, H});
}

void UI::dim() {
    rect({0, 0, W, H}, {12, 10, 22, 120});
    const int w = (int)(W / DOT), h = (int)(H / DOT);
    int had = 0;
    if (veil) SDL_QueryTexture(veil, nullptr, nullptr, &had, nullptr);
    if (had != w) {
        if (veil) SDL_DestroyTexture(veil);
        std::vector<Uint32> px((size_t)w * h);
        for (int y = 0; y < h; y++) for (int x = y & 1; x < w; x += 2) px[(size_t)y * w + x] = 0x820C0A16;
        veil = upload(px, w, h);
        SDL_SetTextureScaleMode(veil, SDL_ScaleModeNearest);
    }
    image(veil, {0, 0, W, H});
}

void UI::dissolve(float amount, SDL_Color c) {
    if (amount <= 0) return;
    if (amount >= 1) { rect({0, 0, W, H}, c); return; }
    const float size = 20;
    std::vector<SDL_FRect> blocks;
    for (int y = 0; y * size < H; y++)
        for (int x = 0; x * size < W; x++) {
            const float out = std::hypot((x * size - W / 2) / (W / 2), (y * size - H / 2) / (H / 2)) / 1.45f; // closes from the edges
            if (amount > .6f * (1 - out) + .4f * bayer(x, y)) blocks.push_back({x * size, y * size, size, size});
        }
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, 255);
    if (!blocks.empty()) SDL_RenderFillRectsF(ren, blocks.data(), (int)blocks.size());
}

// --- Pictures ---
std::string UI::findArt(const Game& g, float& aspect) {
    for (const char* ext : {".png", ".jpg", ".jpeg"}) {
        std::string p = withExtension(g.path, ext);
        int w, h, n;
        if (stbi_info(p.c_str(), &w, &h, &n) && w > 0 && h > 0) {
            aspect = std::clamp((float)w / h, .5f, 2.f);
            return p;
        }
    }
    return "";
}

SDL_Texture* UI::loadImage(const std::string& path) {
    int w = 0, h = 0;
    unsigned char* img = stbi_load(path.c_str(), &w, &h, nullptr, 4);
    if (!img) return nullptr;
    std::vector<Uint32> px((size_t)w * h);
    for (size_t i = 0; i < px.size(); i++) px[i] = (Uint32)img[i * 4 + 3] << 24 | img[i * 4] << 16 | img[i * 4 + 1] << 8 | img[i * 4 + 2];
    stbi_image_free(img);
    return upload(px, w, h);
}

SDL_Texture* UI::makeCover(const Game& g, int lw, int lh) {
    const int w = lw * SS, h = lh * SS;
    std::vector<Uint32> px(w * h);

    int iw = 0, ih = 0;
    unsigned char* img = nullptr;
    for (const char* ext : {".png", ".jpg", ".jpeg"})
        if ((img = stbi_load(withExtension(g.path, ext).c_str(), &iw, &ih, nullptr, 4))) break;

    if (img) {
        // Fill the card, cropping the overflow. Box-average so big covers shrink cleanly.
        float s = std::min((float)iw / w, (float)ih / h);
        float ox = (iw - w * s) / 2, oy = (ih - h * s) / 2;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int x0 = std::clamp((int)(ox + x * s), 0, iw - 1), x1 = std::clamp((int)(ox + (x + 1) * s), x0 + 1, iw);
                int y0 = std::clamp((int)(oy + y * s), 0, ih - 1), y1 = std::clamp((int)(oy + (y + 1) * s), y0 + 1, ih);
                unsigned r = 0, gr = 0, b = 0, n = (x1 - x0) * (y1 - y0);
                for (int v = y0; v < y1; v++)
                    for (int u = x0; u < x1; u++) {
                        const unsigned char* p = img + (v * iw + u) * 4;
                        r += p[0]; gr += p[1]; b += p[2];
                    }
                px[y * w + x] = r / n << 16 | gr / n << 8 | b / n;
            }
        stbi_image_free(img);
    } else {
        // Tint the card with the icon's average colour, weighted towards vivid pixels.
        float r = 0, gr = 0, b = 0, sum = 0;
        for (Uint32 p : g.icon) {
            if (!(p >> 24)) continue;
            float pr = p >> 16 & 255, pg = p >> 8 & 255, pb = p & 255;
            float wgt = std::max({pr, pg, pb}) - std::min({pr, pg, pb}) + 4;
            r += pr * wgt; gr += pg * wgt; b += pb * wgt; sum += wgt;
        }
        if (sum > 0) { r /= sum; gr /= sum; b /= sum; } else { r = 120; gr = 130; b = 145; }
        for (int y = 0; y < h; y++) {
            float t = (float)y / h;
            auto mix = [&](float c) { return (Uint32)std::clamp((c * .55f + 255 * .45f) * (1 - .28f * t), 0.f, 255.f); };
            std::fill_n(&px[y * w], w, mix(r) << 16 | mix(gr) << 8 | mix(b));
        }
        if (!g.icon.empty()) {
            int k = std::min(w, h) * 6 / 10 / 32, x0 = (w - 32 * k) / 2, y0 = (h - 32 * k) / 2;
            for (int y = 0; y < 32 * k; y++)
                for (int x = 0; x < 32 * k; x++)
                    if (Uint32 p = g.icon[y / k * 32 + x / k]; p >> 24) px[(y0 + y) * w + x0 + x] = p & 0xFFFFFF;
        }
    }

    const int d = (int)DOT * SS; // stepped corners
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int cut = std::min(x, w - 1 - x) / d + std::min(y, h - 1 - y) / d;
            if (cut >= 2) px[y * w + x] |= 0xFF000000;
        }
    return upload(px, w, h);
}
