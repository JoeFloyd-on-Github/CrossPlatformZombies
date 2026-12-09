#pragma once
// Converts the Microsoft Rocketbox avatar library (FBX + TGA, as zsim fetch-avatars lays it out) into an avatar
// pack (render/AvatarPack.h) for the app. Uses ufbx (third_party/ufbx). No Qt, no GDAL.
#include <functional>
#include <string>

namespace avatars {

struct ImportOptions {
    std::string sourceDir;      // Contains Assets/Avatars/... and Assets/Animations/...
    std::string outFile;        // e.g. data/avatars/avatars.bin
    int textureSize = 512;      // Layers are this square (power of two, 64..2048)
    std::string only;           // Comma-separated avatar names to import (empty: all found)
    int threads = 0;            // 0: hardware concurrency
};

bool ImportRocketbox(const ImportOptions& opts, std::string& error, const std::function<void(const std::string&)>& log);

} // namespace avatars
