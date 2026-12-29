#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Game {
    std::string path;       // full path to the .nds file
    std::string title;      // from the ROM banner, or the file name
    std::string publisher;
    bool dsiOnly = false;   // needs DSi hardware, which this app doesn't emulate
    std::vector<uint32_t> icon; // 32x32 ARGB, empty if the ROM has none
};

// Reads the header and banner of every .nds file in dir and its subfolders, sorted by title.
std::vector<Game> scanLibrary(const std::string& dir);

// The same path with its extension swapped, e.g. ".sav" or ".png".
std::string withExtension(const std::string& path, const std::string& ext);
