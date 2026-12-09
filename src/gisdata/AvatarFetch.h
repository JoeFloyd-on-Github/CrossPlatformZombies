#pragma once
// Downloads the parts of the Microsoft Rocketbox avatar library (MIT licence,
// github.com/microsoft/Microsoft-Rocketbox) that zsim import-avatars turns into the app's 3D people: every avatar's
// FBX and colour / normal textures, the motion clips the importer uses, and the licence. About 7.4 GB in ~820 files.
// Files already there with the right size are kept, so running it again resumes. Uses GDAL's HTTP client.
#include <functional>
#include <string>

namespace gisdata {

struct AvatarFetchOptions {
    std::string outDir = "data/rocketbox";
    std::string repo = "microsoft/Microsoft-Rocketbox";
    std::string branch = "master";
    int threads = 6;          // Files downloaded at once
};

// Downloads into opts.outDir. The motion clips fetched are render::RocketboxClips() (AvatarPack.h), the list
// import-avatars reads.
bool FetchAvatars(const AvatarFetchOptions& opts, std::string& error, const std::function<void(const std::string&)>& log);

} // namespace gisdata
