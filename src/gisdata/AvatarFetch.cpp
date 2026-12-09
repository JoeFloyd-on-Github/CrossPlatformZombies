#include "AvatarFetch.h"

#include <cpl_http.h>
#include <cpl_json.h>
#include <cpl_string.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

namespace gisdata {
namespace {

const char* kUserAgent = "CrossPlatformZombies/0.1 (avatar fetcher)";

struct Fetched { bool ok = false; std::string error; std::vector<GByte> body; };

Fetched Get(const std::string& url, int timeoutSec) {
    CPLStringList opts;
    opts.SetNameValue("USERAGENT", kUserAgent);
    opts.SetNameValue("TIMEOUT", std::to_string(timeoutSec).c_str());
    opts.SetNameValue("MAX_RETRY", "3");
    opts.SetNameValue("RETRY_DELAY", "5");
    Fetched r;
    CPLHTTPResult* res = CPLHTTPFetch(url.c_str(), opts.List());
    if (!res) { r.error = "no response"; return r; }
    if (res->nStatus != 0 || res->pszErrBuf) r.error = res->pszErrBuf ? res->pszErrBuf : "status " + std::to_string(res->nStatus);
    else { r.ok = true; r.body.assign(res->pabyData, res->pabyData + res->nDataLen); }
    CPLHTTPDestroyResult(res);
    return r;
}

std::string EncodePath(const std::string& path) {   // Each segment URL-encoded, slashes kept
    std::string out;
    size_t p = 0;
    while (p <= path.size()) {
        const size_t s = std::min(path.find('/', p), path.size());
        char* e = CPLEscapeString(path.substr(p, s - p).c_str(), int(s - p), CPLES_URL);
        out += e;
        CPLFree(e);
        if (s < path.size()) out += '/';
        p = s + 1;
    }
    return out;
}

bool EndsWith(const std::string& s, const std::string& end) { return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0; }

} // namespace

const std::vector<std::string>& RocketboxClips() {
    static const std::vector<std::string> clips = {
        "xy/m_walk_neutral_01", "xy/m_walk_neutral_02", "xy/m_walk_neutral_03", "xy/f_walk_neutral_01", "xy/f_walk_neutral_02", "xy/f_walk_neutral_03",
        "xy/m_walk_slow_01", "xy/f_walk_slow_01", "xy/m_walk_fast_01", "xy/f_walk_fast_01", "xy/m_run_neutral_01", "xy/f_run_neutral_01",
        "xy/m_run_fast_01", "xy/f_run_fast_01", "xy/f_walk_injured", "xy/f_walk_bruised", "xy/m_walk_bruised", "xy/f_walk_drunk", "xy/m_walk_drunk",
        "xy/f_run_injured", "xy/m_run_injured",
        "static/m_idle_neutral_01", "static/m_idle_neutral_02", "static/f_idle_neutral_01", "static/f_idle_neutral_02", "static/m_idle_look_around_01",
        "static/f_idle_look_around_01", "static/m_idle_breathe_01", "static/f_idle_breathe_01", "static/m_crouch_idle", "static/f_crouch_idle" };
    return clips;
}

bool FetchAvatars(const AvatarFetchOptions& opts, std::string& error, const std::function<void(const std::string&)>& log) {
    // The repository's file list (one request), then the files wanted from it.
    const std::string treeUrl = "https://api.github.com/repos/" + opts.repo + "/git/trees/" + opts.branch + "?recursive=1";
    log("listing " + opts.repo + " ...");
    const Fetched tree = Get(treeUrl, 120);
    if (!tree.ok) { error = "could not list " + opts.repo + ": " + tree.error; return false; }
    CPLJSONDocument doc;
    if (!doc.LoadMemory(tree.body.data(), int(tree.body.size()))) { error = "unreadable file list from " + treeUrl; return false; }
    const CPLJSONArray entries = doc.GetRoot().GetArray("tree");
    if (!entries.IsValid() || entries.Size() == 0) { error = "empty file list from " + treeUrl + " (rate-limited? try again later)"; return false; }
    if (doc.GetRoot().GetBool("truncated", false)) log("warning: GitHub truncated the file list; some files may be missing");

    std::map<std::string, long long> blobs;   // path -> size
    for (int i = 0; i < entries.Size(); ++i) {
        const CPLJSONObject e = entries[i];
        if (e.GetString("type") == "blob") blobs[e.GetString("path")] = e.GetLong("size", -1);
    }
    struct Want { std::string path; long long size; };
    std::vector<Want> want;
    auto add = [&](const std::string& p) { auto it = blobs.find(p); if (it != blobs.end()) want.push_back({ p, it->second }); return it != blobs.end(); };
    // Avatars: Assets/Avatars/<Adults|Children|Professions>/<Name>/Export/<Name>.fbx (else <Name>_facial.fbx) and the
    // colour and normal textures beside it (no specular or wrinkle maps: the importer doesn't use them).
    std::map<std::string, std::string> avatarDirs;   // dir -> name
    for (const auto& [p, size] : blobs) {
        if (p.rfind("Assets/Avatars/", 0) != 0) continue;
        const size_t exp = p.find("/Export/");
        if (exp == std::string::npos || !EndsWith(p, ".fbx")) continue;
        const std::string dir = p.substr(0, exp);
        avatarDirs[dir] = dir.substr(dir.rfind('/') + 1);
    }
    size_t avatars = 0;
    for (const auto& [dir, name] : avatarDirs) {
        if (!add(dir + "/Export/" + name + ".fbx") && !add(dir + "/Export/" + name + "_facial.fbx")) continue;
        ++avatars;
        for (auto it = blobs.lower_bound(dir + "/Textures/"); it != blobs.end() && it->first.rfind(dir + "/Textures/", 0) == 0; ++it) {
            const std::string file = it->first.substr(dir.size() + 10);
            if (file.find('/') != std::string::npos || !EndsWith(file, ".tga") || file.find("_specular") != std::string::npos ||
                file.find("_wrinkle") != std::string::npos) continue;
            want.push_back({ it->first, it->second });
        }
    }
    size_t clips = 0;
    for (const std::string& c : RocketboxClips()) {
        const size_t slash = c.find('/');
        if (add("Assets/Animations/all_animations_max_motextr_" + c.substr(0, slash) + "/" + c.substr(slash + 1) + ".max.fbx")) ++clips;
        else log("not in the repository: clip " + c);
    }
    if (!add("LICENSE.md")) add("LICENSE");
    if (avatars == 0) { error = "no avatars found in " + opts.repo; return false; }

    // Download what isn't already there (a file of the listed size counts as done).
    long long total = 0, todoBytes = 0;
    std::vector<Want> todo;
    for (const Want& w : want) {
        total += std::max(0LL, w.size);
        std::error_code ec;
        const fs::path f = fs::path(opts.outDir) / w.path;
        if (fs::exists(f, ec) && (w.size < 0 || (long long)fs::file_size(f, ec) == w.size)) continue;
        todo.push_back(w);
        todoBytes += std::max(0LL, w.size);
    }
    char line[256];
    std::snprintf(line, sizeof line, "%zu avatars, %zu clips: %zu files, %.1f GB; %zu files (%.1f GB) to download into %s", avatars, clips,
                  want.size(), total / 1e9, todo.size(), todoBytes / 1e9, opts.outDir.c_str());
    log(line);

    std::atomic<size_t> next{ 0 }, done{ 0 };
    std::atomic<long long> bytes{ 0 };
    std::mutex logMutex;
    std::vector<std::string> failed;
    const std::string raw = "https://raw.githubusercontent.com/" + opts.repo + "/" + opts.branch + "/";
    std::vector<std::thread> pool;
    for (int t = 0; t < std::max(1, opts.threads); ++t)
        pool.emplace_back([&] {
            for (size_t i; (i = next++) < todo.size();) {
                const Want& w = todo[i];
                const fs::path f = fs::path(opts.outDir) / w.path;
                std::error_code ec;
                fs::create_directories(f.parent_path(), ec);
                Fetched r = Get(raw + EncodePath(w.path), 900);
                bool ok = r.ok && (w.size < 0 || (long long)r.body.size() == w.size);
                if (ok) {   // Written beside, then renamed: an interrupted run never leaves a short file behind
                    const fs::path part = f.string() + ".part";
                    FILE* out = std::fopen(part.string().c_str(), "wb");
                    ok = out && std::fwrite(r.body.data(), 1, r.body.size(), out) == r.body.size();
                    if (out && std::fclose(out) != 0) ok = false;
                    if (ok) fs::rename(part, f, ec);
                    ok = ok && !ec;
                }
                bytes += (long long)r.body.size();
                std::lock_guard<std::mutex> lk(logMutex);
                ++done;
                if (!ok) {
                    failed.push_back(w.path);
                    log("FAILED " + w.path + (r.ok ? " (wrong size)" : ": " + r.error));
                } else if (done % 25 == 0 || done == todo.size()) {
                    std::snprintf(line, sizeof line, "[%zu/%zu] %.2f of %.2f GB", done.load(), todo.size(), bytes / 1e9, todoBytes / 1e9);
                    log(line);
                }
            }
        });
    for (auto& t : pool) t.join();
    if (!failed.empty()) {
        error = std::to_string(failed.size()) + " files failed; run zsim fetch-avatars again to retry them";
        return false;
    }
    log("done. Next: zsim import-avatars --src " + opts.outDir);
    return true;
}

} // namespace gisdata
