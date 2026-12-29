#include "library.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <memory>

namespace fs = std::filesystem;

static std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

static uint32_t le32(const uint8_t* p) {
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

// Banner titles are fixed-size UTF-16LE. DS titles stay within the BMP.
static std::string utf16(const uint8_t* p, int maxChars) {
    std::string out;
    for (int i = 0; i < maxChars; i++) {
        unsigned c = p[i * 2] | p[i * 2 + 1] << 8;
        if (!c) break;
        if (c == '\r') continue;
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xC0 | c >> 6); out += (char)(0x80 | (c & 63)); }
        else if (c < 0xD800 || c > 0xDFFF) {
            out += (char)(0xE0 | c >> 12);
            out += (char)(0x80 | ((c >> 6) & 63));
            out += (char)(0x80 | (c & 63));
        }
    }
    return out;
}

static std::vector<uint32_t> decodeIcon(const uint8_t* tiles, const uint8_t* pal) {
    std::vector<uint32_t> px(32 * 32);
    for (int i = 0; i < 32 * 32; i++) {
        int tile = i / 64, in = i % 64;
        int x = (tile % 4) * 8 + in % 8, y = (tile / 4) * 8 + in / 8;
        int idx = (tiles[i / 2] >> ((i & 1) * 4)) & 15;
        unsigned c = pal[idx * 2] | pal[idx * 2 + 1] << 8;
        auto up = [](unsigned v) { return (v & 31) * 255 / 31; };
        px[y * 32 + x] = idx ? 0xFF000000u | up(c) << 16 | up(c >> 5) << 8 | up(c >> 10) : 0;
    }
    return px;
}

static bool readGame(const std::string& path, Game& g) {
    std::unique_ptr<FILE, int (*)(FILE*)> f(fopen(path.c_str(), "rb"), fclose);
    uint8_t head[0x200];
    if (!f || fread(head, 1, sizeof head, f.get()) != sizeof head) return false;

    g.path = path;
    g.title = fs::path(path).stem().string();
    g.dsiOnly = head[0x12] == 3;

    uint32_t off = le32(head + 0x68);
    uint8_t ban[0x840];
    if (!off || fseek(f.get(), off, SEEK_SET) || fread(ban, 1, sizeof ban, f.get()) != sizeof ban)
        return true;

    g.icon = decodeIcon(ban + 0x20, ban + 0x220);

    // "Title\nSubtitle\nPublisher": the last line is the publisher if there are 2+.
    std::vector<std::string> lines(1);
    for (char c : utf16(ban + 0x340, 128)) {
        if (c == '\n') lines.emplace_back();
        else lines.back() += c;
    }
    lines.erase(std::remove_if(lines.begin(), lines.end(),
        [](const std::string& s) { return s.find_first_not_of(' ') == std::string::npos; }), lines.end());
    if (lines.size() > 1) { g.publisher = lines.back(); lines.pop_back(); }
    if (!lines.empty()) {
        g.title = lines[0];
        for (size_t i = 1; i < lines.size(); i++) g.title += " " + lines[i];
    }
    return true;
}

std::vector<Game> scanLibrary(const std::string& dir) {
    std::vector<Game> games;
    std::error_code ec;
    const auto opts = fs::directory_options::skip_permission_denied;
    for (fs::recursive_directory_iterator it(dir, opts, ec), end; !ec && it != end; it.increment(ec)) {
        std::string name = it->path().filename().string();
        std::error_code type;
        if (it->is_directory(type)) {
            if (name[0] == '.' || it.depth() >= 3) it.disable_recursion_pending();
            continue;
        }
        if (name[0] == '.' || lower(it->path().extension().string()) != ".nds") continue;
        Game g;
        if (readGame(it->path().string(), g)) games.push_back(std::move(g));
    }
    std::sort(games.begin(), games.end(),
        [](const Game& a, const Game& b) { return lower(a.title) < lower(b.title); });
    return games;
}

std::string withExtension(const std::string& path, const std::string& ext) {
    return fs::path(path).replace_extension(ext).string();
}
