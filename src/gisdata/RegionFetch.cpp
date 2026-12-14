#include "RegionFetch.h"

#include <cpl_http.h>
#include <zlib.h>
#include <cpl_json.h>
#include <cstring>
#include <cpl_string.h>
#include <cpl_vsi.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include "SimConstants.h"

namespace fs = std::filesystem;

namespace gisdata {
namespace {

const char* kUserAgent = "CrossPlatformZombies/0.1 (region pack fetcher)";

std::string Fmt(const char* f, ...) {
    char buf[2048];
    va_list ap; va_start(ap, f); std::vsnprintf(buf, sizeof buf, f, ap); va_end(ap);
    return buf;
}

std::string UrlEncode(const std::string& s) {
    char* e = CPLEscapeString(s.c_str(), (int)s.size(), CPLES_URL);
    std::string r = e; CPLFree(e); return r;
}

struct HttpResult { bool ok = false; std::string error; std::vector<GByte> body; std::string contentType; };

// GET (or POST when postFields is set) into memory.
HttpResult HttpFetch(const std::string& url, const std::string& postFields = {}, int timeoutSec = 600) {
    CPLStringList opts;
    opts.SetNameValue("USERAGENT", kUserAgent);
    opts.SetNameValue("TIMEOUT", std::to_string(timeoutSec).c_str());
    opts.SetNameValue("MAX_RETRY", "3");
    opts.SetNameValue("RETRY_DELAY", "10");
    if (!postFields.empty()) opts.SetNameValue("POSTFIELDS", postFields.c_str());
    HttpResult r;
    CPLHTTPResult* res = CPLHTTPFetch(url.c_str(), opts.List());
    if (!res) { r.error = "no response"; return r; }
    if (res->nStatus != 0 || res->pszErrBuf) {
        r.error = res->pszErrBuf ? res->pszErrBuf : Fmt("status %d", res->nStatus);
    } else {
        r.ok = true;
        r.body.assign(res->pabyData, res->pabyData + res->nDataLen);
        if (res->pszContentType) r.contentType = res->pszContentType;
    }
    CPLHTTPDestroyResult(res);
    return r;
}

bool WriteFile(const std::string& path, const std::vector<GByte>& data) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    return std::fclose(f) == 0 && ok;
}

bool LooksLikeTiff(const std::vector<GByte>& b) {
    return b.size() > 4 && ((b[0] == 'I' && b[1] == 'I') || (b[0] == 'M' && b[1] == 'M'));
}

// Opens bytes as a GDAL raster via /vsimem.
std::unique_ptr<GDALDataset> OpenMemRaster(const std::vector<GByte>& bytes, const std::string& name) {
    const std::string path = "/vsimem/" + name;
    VSILFILE* f = VSIFileFromMemBuffer(path.c_str(), const_cast<GByte*>(bytes.data()), bytes.size(), FALSE);
    if (!f) return nullptr;
    VSIFCloseL(f);
    return std::unique_ptr<GDALDataset>(GDALDataset::Open(path.c_str(), GDAL_OF_RASTER | GDAL_OF_READONLY));
}

// Parses an OSM "other_tags" HSTORE string: "key"=>"value","k2"=>"v2".
std::map<std::string, std::string> ParseHstore(const char* s) {
    std::map<std::string, std::string> out;
    if (!s) return out;
    auto readQuoted = [&](const char*& p, std::string& v) {
        v.clear();
        if (*p != '"') return false;
        ++p;
        while (*p && *p != '"') { if (*p == '\\' && p[1]) ++p; v += *p++; }
        if (*p != '"') return false;
        ++p; return true;
    };
    const char* p = s;
    std::string k, v;
    while (*p) {
        if (!readQuoted(p, k)) break;
        if (p[0] != '=' || p[1] != '>') break;
        p += 2;
        if (!readQuoted(p, v)) break;
        out[k] = v;
        if (*p == ',') ++p;
    }
    return out;
}

// ---------------------------------------------------------------- OSM

std::string OverpassQuery(const BBox& b) {
    const std::string bb = Fmt("(%.7f,%.7f,%.7f,%.7f)", b.minLat, b.minLon, b.maxLat, b.maxLon);
    return "[out:xml][timeout:900][maxsize:1073741824];\n(\n"
           "  way[\"highway\"]" + bb + ";\n"
           "  way[\"building\"]" + bb + ";\n  relation[\"building\"]" + bb + ";\n"
           "  way[\"landuse\"]" + bb + ";\n  relation[\"landuse\"]" + bb + ";\n"
           "  way[\"natural\"]" + bb + ";\n  relation[\"natural\"]" + bb + ";\n"
           "  way[\"leisure\"]" + bb + ";\n  relation[\"leisure\"]" + bb + ";\n"
           "  way[\"waterway\"]" + bb + ";\n"
           "  node[\"amenity\"]" + bb + ";\n  node[\"shop\"]" + bb + ";\n  node[\"healthcare\"]" + bb + ";\n"
           "  way[\"power\"]" + bb + ";\n  node[\"power\"~\"substation|plant|generator|transformer\"]" + bb + ";\n"
           ");\n(._;>;);\nout body;\n";
}

// Power infrastructure only (the "power" source): lines, substations, plants. Small: one request.
std::string OverpassPowerQuery(const BBox& b) {
    const std::string bb = Fmt("(%.7f,%.7f,%.7f,%.7f)", b.minLat, b.minLon, b.maxLat, b.maxLon);
    return "[out:xml][timeout:300];\n(\n"
           "  way[\"power\"~\"line|minor_line|cable|substation|plant\"]" + bb + ";\n"
           "  relation[\"power\"~\"substation|plant\"]" + bb + ";\n"
           "  node[\"power\"~\"substation|plant|generator|transformer\"]" + bb + ";\n"
           ");\n(._;>;);\nout body;\n";
}

// Overpass reports errors as HTML; pull out the <strong> error lines.
std::string OverpassError(const std::vector<GByte>& bytes) {
    std::string body(bytes.begin(), bytes.end()), msg;
    for (size_t p = 0; (p = body.find("<strong", p)) != std::string::npos;) {
        size_t a = body.find('>', p), b = body.find("</p>", a);
        if (a == std::string::npos || b == std::string::npos) break;
        msg += body.substr(a + 1, b - a - 1) + " ";
        p = b;
    }
    return msg.empty() ? body.substr(0, 300) : msg;
}

bool IsCompleteOsmXml(const std::string& path) {
    std::error_code ec;
    auto size = fs::file_size(path, ec);
    if (ec || size < 20) return false;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char tail[64] = {};
    std::fseek(f, -(long)std::min<uintmax_t>(size, 63), SEEK_END);
    size_t n = std::fread(tail, 1, 63, f);
    std::fclose(f);
    return std::string(tail, n).find("</osm>") != std::string::npos;
}

// Downloads the region from Overpass in tiles of at most kOverpassTileMeters on a side, so large regions
// stay under the servers' time and memory limits. Tiles already on disk are kept, so an interrupted
// fetch resumes where it stopped. Each tile tries every server in turn.
const double kOverpassTileMeters = 8000.0;

bool DownloadOverpassTiles(const FetchOptions& opt, const BBox& box, std::vector<std::string>& files, const FetchLog& log) {
    std::vector<std::string> servers;
    if (!opt.overpassUrl.empty()) servers.push_back(opt.overpassUrl);
    for (const char* s : { "https://overpass-api.de/api/interpreter", "https://overpass.kumi.systems/api/interpreter",
                           "https://maps.mail.ru/osm/tools/overpass/api/interpreter" })
        if (std::find(servers.begin(), servers.end(), s) == servers.end()) servers.push_back(s);

    const double midLat = (box.minLat + box.maxLat) / 2;
    const double wM = (box.maxLon - box.minLon) * METERS_PER_DEG_LAT * std::cos(midLat * PI / 180.0);
    const double hM = (box.maxLat - box.minLat) * METERS_PER_DEG_LAT;
    const int nx = std::max(1, (int)std::ceil(wM / kOverpassTileMeters)), ny = std::max(1, (int)std::ceil(hM / kOverpassTileMeters));
    const fs::path dir = fs::path(opt.packDir) / "osm";
    std::error_code ec;
    if (opt.refresh) fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    bool ok = true;
    double totalMB = 0;
    for (int ty = 0; ty < ny; ++ty) for (int tx = 0; tx < nx; ++tx) {
        const int idx = ty * nx + tx + 1;
        const std::string path = (dir / Fmt("tile_%02d_%02d.osm", ty, tx)).string();
        files.push_back(path);
        if (IsCompleteOsmXml(path)) { log(Fmt("OSM: tile %d/%d already downloaded", idx, nx * ny)); continue; }
        const BBox t = { box.minLon + (box.maxLon - box.minLon) * tx / nx, box.minLat + (box.maxLat - box.minLat) * ty / ny,
                         box.minLon + (box.maxLon - box.minLon) * (tx + 1) / nx, box.minLat + (box.maxLat - box.minLat) * (ty + 1) / ny };
        bool got = false;
        for (int round = 0; round < 2 && !got; ++round) {
            for (const auto& server : servers) {
                log(Fmt("OSM: tile %d/%d from %s", idx, nx * ny, server.c_str()));
                auto r = HttpFetch(server, "data=" + UrlEncode(OverpassQuery(t)), 1200);
                if (!r.ok) { log("OSM:   failed: " + r.error); continue; }
                if (r.body.size() < 100 || std::string(r.body.begin(), r.body.begin() + 100).find("<osm") == std::string::npos) {
                    log("OSM:   no OSM data: " + OverpassError(r.body)); continue;
                }
                if (!WriteFile(path, r.body) || !IsCompleteOsmXml(path)) { log("OSM:   incomplete download"); continue; }
                totalMB += r.body.size() / 1e6;
                got = true;
                break;
            }
            if (!got && round == 0) { log("OSM: all servers failed for this tile; waiting 60 s before one more round"); CPLSleep(60); }
        }
        if (!got) ok = false;
    }
    if (totalMB > 0) log(Fmt("OSM: %.1f MB downloaded in this run", totalMB));
    if (!ok) log("OSM: some tiles failed; re-run the same command to fetch only the missing ones");
    return ok;
}

bool FetchOsm(const FetchOptions& opt, const BBox& box, Manifest& man, const FetchLog& log) {
    SourceInfo info;
    info.id = "osm";
    info.name = "OpenStreetMap";
    info.license = "© OpenStreetMap contributors, ODbL 1.0 (https://www.openstreetmap.org/copyright)";
    std::vector<std::string> files;
    if (opt.osmFiles.empty()) {
        if (!DownloadOverpassTiles(opt, box, files, log)) return false;
        info.url = opt.overpassUrl.empty() ? "Overpass API" : opt.overpassUrl;
        info.file = "osm/";
        std::error_code ec;
        fs::remove(fs::path(opt.packDir) / "osm.osm", ec);   // Single-file layout from earlier versions
    } else {
        files = opt.osmFiles;
        for (const auto& f : opt.osmFiles) info.url += (info.url.empty() ? "" : " ") + fs::path(f).filename().string();
    }
    long long n = 0;
    if (!ImportOsm(files, (fs::path(opt.packDir) / "vector.gpkg").string(), box, &n, log)) return false;
    info.fetched = NowIso8601();
    info.features = n;
    man.Upsert(info);
    return true;
}

// ---------------------------------------------------------------- Power (OSM power=* only)

// The power grid alone, for packs built before the OSM import kept it (one small Overpass request, or the
// --osm-file extracts). Replaces only the pack's power layer.
bool FetchPower(const FetchOptions& opt, const BBox& box, Manifest& man, const FetchLog& log) {
    SourceInfo info;
    info.id = "power";
    info.name = "OpenStreetMap power lines and substations";
    info.license = "\u00A9 OpenStreetMap contributors, ODbL 1.0 (https://www.openstreetmap.org/copyright)";
    std::vector<std::string> files = opt.osmFiles;
    if (files.empty()) {
        std::vector<std::string> servers;
        if (!opt.overpassUrl.empty()) servers.push_back(opt.overpassUrl);
        for (const char* s : { "https://overpass-api.de/api/interpreter", "https://overpass.kumi.systems/api/interpreter" })
            if (std::find(servers.begin(), servers.end(), s) == servers.end()) servers.push_back(s);
        const std::string path = (fs::path(opt.packDir) / "power.osm").string();
        bool got = false;
        for (const auto& server : servers) {
            log("Power: querying " + server);
            auto r = HttpFetch(server, "data=" + UrlEncode(OverpassPowerQuery(box)), 600);
            if (!r.ok) { log("Power:   failed: " + r.error); continue; }
            if (r.body.size() < 40 || std::string(r.body.begin(), r.body.begin() + std::min<size_t>(100, r.body.size())).find("<osm") == std::string::npos) {
                log("Power:   no OSM data: " + OverpassError(r.body)); continue;
            }
            if (!WriteFile(path, r.body)) { log("Power: cannot write " + path); return false; }
            got = true;
            info.url = server;
            break;
        }
        if (!got) return false;
        files = { path };
    } else {
        for (const auto& f : files) info.url += (info.url.empty() ? "" : " ") + fs::path(f).filename().string();
    }
    long long n = 0;
    if (!ImportOsm(files, (fs::path(opt.packDir) / "vector.gpkg").string(), box, &n, log, true)) return false;
    info.file = "vector.gpkg#power";
    info.fetched = NowIso8601();
    info.features = n;
    man.Upsert(info);
    return true;
}

// ---------------------------------------------------------------- DEM (USGS 3DEP)

bool FetchDem(const FetchOptions& opt, const BBox& box, Manifest& man, const FetchLog& log) {
    const std::string base = "https://elevation.nationalmap.gov/arcgis/rest/services/3DEPElevation/ImageServer/exportImage";
    // ~1/3 arc-second (about 10 m) pixels, requested in tiles of at most 2000 x 2000.
    const double res = 1.0 / 10800.0;
    const int W = (int)std::ceil((box.maxLon - box.minLon) / res), H = (int)std::ceil((box.maxLat - box.minLat) / res);
    const int T = 2000;
    const std::string out = (fs::path(opt.packDir) / "dem.tif").string();
    GDALDriver* gtiff = GetGDALDriverManager()->GetDriverByName("GTiff");
    CPLStringList co;
    co.SetNameValue("COMPRESS", "DEFLATE"); co.SetNameValue("PREDICTOR", "3"); co.SetNameValue("TILED", "YES");
    std::unique_ptr<GDALDataset> dst(gtiff->Create(out.c_str(), W, H, 1, GDT_Float32, co.List()));
    if (!dst) { log("DEM: cannot create " + out); return false; }
    double gt[6] = { box.minLon, res, 0, box.maxLat, 0, -res };
    dst->SetGeoTransform(gt);
    OGRSpatialReference srs; srs.importFromEPSG(4326); srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    dst->SetSpatialRef(&srs);
    GDALRasterBand* band = dst->GetRasterBand(1);
    band->SetNoDataValue(-9999.0);

    const int tilesX = (W + T - 1) / T, tilesY = (H + T - 1) / T;
    std::vector<float> buf;
    for (int ty = 0; ty < tilesY; ++ty) for (int tx = 0; tx < tilesX; ++tx) {
        const int x0 = tx * T, y0 = ty * T, tw = std::min(T, W - x0), th = std::min(T, H - y0);
        const double w = box.minLon + x0 * res, e = w + tw * res, n = box.maxLat - y0 * res, s = n - th * res;
        const std::string url = base + Fmt("?bbox=%.8f,%.8f,%.8f,%.8f&bboxSR=4326&imageSR=4326&size=%d,%d"
            "&format=tiff&pixelType=F32&noData=-9999&interpolation=RSP_BilinearInterpolation&f=image", w, s, e, n, tw, th);
        log(Fmt("DEM: tile %d/%d (%dx%d px)", ty * tilesX + tx + 1, tilesX * tilesY, tw, th));
        auto r = HttpFetch(url);
        if (!r.ok || !LooksLikeTiff(r.body)) { log("DEM: 3DEP request failed: " + (r.ok ? std::string("not a TIFF") : r.error)); return false; }
        auto tile = OpenMemRaster(r.body, "dem_tile.tif");
        if (!tile || tile->GetRasterXSize() != tw || tile->GetRasterYSize() != th) { log("DEM: unexpected tile"); VSIUnlink("/vsimem/dem_tile.tif"); return false; }
        buf.resize((size_t)tw * th);
        CPLErr err = tile->GetRasterBand(1)->RasterIO(GF_Read, 0, 0, tw, th, buf.data(), tw, th, GDT_Float32, 0, 0);
        tile.reset();
        VSIUnlink("/vsimem/dem_tile.tif");
        if (err != CE_None || band->RasterIO(GF_Write, x0, y0, tw, th, buf.data(), tw, th, GDT_Float32, 0, 0) != CE_None) {
            log("DEM: raster I/O failed"); return false;
        }
    }
    dst.reset();
    man.Upsert({ "dem", "USGS 3D Elevation Program (3DEP), 1/3 arc-second", base,
                 "Public domain, U.S. Geological Survey", "dem.tif", NowIso8601(), (long long)W * H });
    log(Fmt("DEM: %dx%d grid written", W, H));
    return true;
}

// ---------------------------------------------------------------- Land cover (NLCD)

bool FetchLandCover(const FetchOptions& opt, const BBox& box, Manifest& man, const FetchLog& log) {
    const std::string base = "https://www.mrlc.gov/geoserver/mrlc_download/wcs";
    const std::string cov = "mrlc_download:NLCD_2021_Land_Cover_L48";
    const double res = 1.0 / 3600.0;   // ~30 m
    const int W = std::min(8000, (int)std::ceil((box.maxLon - box.minLon) / res));
    const int H = std::min(8000, (int)std::ceil((box.maxLat - box.minLat) / res));
    const std::string url = base + Fmt("?service=WCS&version=1.0.0&request=GetCoverage&coverage=%s&crs=EPSG:4326"
        "&bbox=%.8f,%.8f,%.8f,%.8f&width=%d&height=%d&format=GeoTIFF", cov.c_str(), box.minLon, box.minLat, box.maxLon, box.maxLat, W, H);
    log(Fmt("Land cover: requesting NLCD 2021 (%dx%d px)", W, H));
    auto r = HttpFetch(url);
    if (!r.ok || !LooksLikeTiff(r.body)) {
        log("Land cover: NLCD request failed: " + (r.ok ? std::string(r.body.begin(), r.body.begin() + std::min<size_t>(r.body.size(), 300)) : r.error));
        return false;
    }
    const std::string out = (fs::path(opt.packDir) / "landcover.tif").string();
    if (!WriteFile(out, r.body)) { log("Land cover: cannot write " + out); return false; }
    man.Upsert({ "landcover", "NLCD 2021 Land Cover (CONUS)", base + "?coverage=" + cov,
                 "Public domain, U.S. Geological Survey / MRLC", "landcover.tif", NowIso8601(), (long long)W * H });
    log("Land cover: written");
    return true;
}

// ---------------------------------------------------------------- Census blocks (TIGERweb)

bool FetchCensus(const FetchOptions& opt, const BBox& box, Manifest& man, const FetchLog& log) {
    const std::string base = "https://tigerweb.geo.census.gov/arcgis/rest/services/TIGERweb/tigerWMS_Census2020/MapServer/10/query";
    const std::string gpkg = (fs::path(opt.packDir) / "vector.gpkg").string();
    GDALDriver* drv = GetGDALDriverManager()->GetDriverByName("GPKG");
    std::unique_ptr<GDALDataset> ds(GDALDataset::Open(gpkg.c_str(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    if (!ds) ds.reset(drv->Create(gpkg.c_str(), 0, 0, 0, GDT_Unknown, nullptr));
    if (!ds) { log("Census: cannot open " + gpkg); return false; }
    for (int i = 0; i < ds->GetLayerCount(); ++i)
        if (std::string(ds->GetLayer(i)->GetName()) == "census_blocks") { ds->DeleteLayer(i); break; }
    OGRSpatialReference srs; srs.importFromEPSG(4326); srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRLayer* lyr = ds->CreateLayer("census_blocks", &srs, wkbMultiPolygon, nullptr);
    for (auto [name, type] : { std::pair{ "geoid", OFTString }, { "pop100", OFTInteger }, { "hu100", OFTInteger }, { "arealand", OFTInteger64 } }) {
        OGRFieldDefn f(name, type); if (lyr->CreateField(&f) != OGRERR_NONE) return false;
    }

    const int page = 1000;
    long long total = 0, pop = 0;
    ds->StartTransaction();
    for (int offset = 0;; offset += page) {
        const std::string url = base + Fmt("?geometry=%.8f,%.8f,%.8f,%.8f&geometryType=esriGeometryEnvelope&inSR=4326"
            "&spatialRel=esriSpatialRelIntersects&outFields=GEOID,POP100,HU100,AREALAND&outSR=4326&returnGeometry=true"
            "&orderByFields=OBJECTID&resultOffset=%d&resultRecordCount=%d&f=geojson",
            box.minLon, box.minLat, box.maxLon, box.maxLat, offset, page);
        auto r = HttpFetch(url);
        if (!r.ok) { log("Census: TIGERweb request failed: " + r.error); ds->RollbackTransaction(); return false; }
        const std::string mem = "/vsimem/census_page.geojson";
        VSILFILE* f = VSIFileFromMemBuffer(mem.c_str(), r.body.data(), r.body.size(), FALSE);
        VSIFCloseL(f);
        int got = 0;
        {
            std::unique_ptr<GDALDataset> page(GDALDataset::Open(mem.c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
            if (!page || page->GetLayerCount() == 0) {
                log("Census: unexpected response: " + std::string(r.body.begin(), r.body.begin() + std::min<size_t>(r.body.size(), 300)));
                VSIUnlink(mem.c_str()); ds->RollbackTransaction(); return false;
            }
            for (auto& src : *page->GetLayer(0)) {
                OGRFeature dst(lyr->GetLayerDefn());
                dst.SetField("geoid", src->GetFieldAsString("GEOID"));
                dst.SetField("pop100", src->GetFieldAsInteger("POP100"));
                dst.SetField("hu100", src->GetFieldAsInteger("HU100"));
                dst.SetField("arealand", src->GetFieldAsInteger64("AREALAND"));
                if (OGRGeometry* g = src->GetGeometryRef()) dst.SetGeometry(OGRGeometryFactory::forceToMultiPolygon(g->clone()));
                if (lyr->CreateFeature(&dst) != OGRERR_NONE) continue;
                pop += src->GetFieldAsInteger("POP100");
                ++got;
            }
        }
        VSIUnlink(mem.c_str());
        total += got;
        log(Fmt("Census: %lld blocks", total));
        if (got < page) break;
    }
    ds->CommitTransaction();
    man.Upsert({ "census", "U.S. Census Bureau 2020 Census blocks (POP100, HU100) via TIGERweb", base,
                 "Public domain, U.S. Census Bureau", "vector.gpkg#census_blocks", NowIso8601(), total });
    log(Fmt("Census: %lld blocks, population %lld", total, pop));
    return true;
}

// ---------------------------------------------------------------- Jobs (LEHD LODES 8 WAC)

const char* StateAbbrev(const std::string& fips) {
    static const std::map<std::string, const char*> k = {
        {"01","al"},{"02","ak"},{"04","az"},{"05","ar"},{"06","ca"},{"08","co"},{"09","ct"},{"10","de"},{"11","dc"},{"12","fl"},
        {"13","ga"},{"15","hi"},{"16","id"},{"17","il"},{"18","in"},{"19","ia"},{"20","ks"},{"21","ky"},{"22","la"},{"23","me"},
        {"24","md"},{"25","ma"},{"26","mi"},{"27","mn"},{"28","ms"},{"29","mo"},{"30","mt"},{"31","ne"},{"32","nv"},{"33","nh"},
        {"34","nj"},{"35","nm"},{"36","ny"},{"37","nc"},{"38","nd"},{"39","oh"},{"40","ok"},{"41","or"},{"42","pa"},{"44","ri"},
        {"45","sc"},{"46","sd"},{"47","tn"},{"48","tx"},{"49","ut"},{"50","vt"},{"51","va"},{"53","wa"},{"54","wv"},{"55","wi"},
        {"56","wy"},{"72","pr"} };
    auto it = k.find(fips);
    return it == k.end() ? nullptr : it->second;
}

bool FetchJobs(const FetchOptions& opt, const BBox&, Manifest& man, const FetchLog& log) {
    const std::string gpkg = (fs::path(opt.packDir) / "vector.gpkg").string();
    std::unique_ptr<GDALDataset> ds(GDALDataset::Open(gpkg.c_str(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    OGRLayer* lyr = ds ? ds->GetLayerByName("census_blocks") : nullptr;
    if (!lyr) { log("Jobs: the pack has no census blocks yet (fetch census first)"); return false; }
    std::map<std::string, long long> jobs;
    std::set<std::string> states;
    for (auto& f : *lyr) { std::string g = f->GetFieldAsString("geoid"); jobs[g] = 0; if (g.size() >= 2) states.insert(g.substr(0, 2)); }

    std::string usedUrls;
    for (const std::string& fips : states) {
        const char* st = StateAbbrev(fips);
        if (!st) { log("Jobs: no LODES data for state FIPS " + fips); continue; }
        bool got = false;
        for (int year = 2024; year >= 2019 && !got; --year) {
          const std::string url = Fmt("https://lehd.ces.census.gov/data/lodes/LODES8/%s/wac/%s_wac_S000_JT00_%d.csv.gz", st, st, year);
          // Downloads of these files sometimes arrive truncated (the gzip stream ends early); retry those.
          for (int attempt = 1; attempt <= 3 && !got; ++attempt) {
            auto r = HttpFetch(url);
            if (!r.ok || r.body.size() < 2 || r.body[0] != 0x1f || r.body[1] != 0x8b) break;   // Not gzip: no such year
            std::map<std::string, long long> found;
            // Decompress with zlib directly: GDAL's /vsigzip/ over /vsimem/ reports Z_BUF_ERROR part-way through
            // these (valid) files and stops early, silently losing most blocks.
            std::string text;
            bool inflated = false;
            {
                z_stream zs{};
                if (inflateInit2(&zs, 15 + 32) == Z_OK) {   // 15 + 32: gzip or zlib header, auto-detected
                    zs.next_in = r.body.data(); zs.avail_in = (uInt)r.body.size();
                    char buf[1 << 16];
                    int rc = Z_OK;
                    while (rc == Z_OK) {
                        zs.next_out = (Bytef*)buf; zs.avail_out = sizeof buf;
                        rc = inflate(&zs, Z_NO_FLUSH);
                        text.append(buf, sizeof buf - zs.avail_out);
                        if (rc == Z_STREAM_END && zs.avail_in > 0) { inflateReset(&zs); rc = Z_OK; }   // Multi-member gzip
                    }
                    inflated = rc == Z_STREAM_END;
                    inflateEnd(&zs);
                }
            }
            long long matched = 0;
            for (size_t pos = text.find('\n'); inflated && pos != std::string::npos && pos + 1 < text.size();) {   // Skip the header
                const size_t start = pos + 1, end = text.find('\n', start), comma = text.find(',', start);
                if (comma != std::string::npos && (end == std::string::npos || comma < end)) {
                    const std::string geoid = text.substr(start, comma - start);
                    if (jobs.count(geoid)) { found[geoid] = std::atoll(text.c_str() + comma + 1); ++matched; }
                }
                pos = end;
            }
            if (!inflated) {
                log(Fmt("Jobs: LODES %s %d could not be decompressed (%zu bytes), retrying (%d/3)", st, year, r.body.size(), attempt));
                continue;
            }
            for (const auto& [g, n] : found) jobs[g] = n;
            log(Fmt("Jobs: LODES %s %d, %lld blocks with jobs in the region", st, year, matched));
            usedUrls += (usedUrls.empty() ? "" : " ") + url;
            got = true;
          }
        }
        if (!got) log(std::string("Jobs: no LODES WAC file found for ") + st);
    }
    if (usedUrls.empty()) return false;

    if (lyr->GetLayerDefn()->GetFieldIndex("jobs") < 0) {
        OGRFieldDefn fd("jobs", OFTInteger64);
        if (lyr->CreateField(&fd) != OGRERR_NONE) { log("Jobs: cannot add the jobs field"); return false; }
    }
    long long total = 0;
    ds->StartTransaction();
    lyr->ResetReading();
    for (auto& f : *lyr) {
        const long long n = jobs[f->GetFieldAsString("geoid")];
        f->SetField("jobs", (GIntBig)n);
        total += n;
        if (lyr->SetFeature(f.get()) != OGRERR_NONE) { ds->RollbackTransaction(); log("Jobs: cannot update census blocks"); return false; }
    }
    ds->CommitTransaction();
    man.Upsert({ "jobs", "LEHD LODES 8 Workplace Area Characteristics (all jobs, C000)", usedUrls,
                 "Public domain, U.S. Census Bureau LEHD", "vector.gpkg#census_blocks.jobs", NowIso8601(), total });
    log(Fmt("Jobs: %lld jobs in the region's census blocks", total));
    return true;
}

// ---------------------------------------------------------------- Weather (NOAA NCEI 1991-2020 normals)

bool FetchWeather(const FetchOptions& opt, const BBox& box, Manifest& man, const FetchLog& log) {
    const double lat = (box.minLat + box.maxLat) / 2, lon = (box.minLon + box.maxLon) / 2;
    struct Cand { std::string id, name; double lat, lon, dist; };
    std::vector<Cand> cands;
    for (double pad : { 0.3, 1.0, 3.0 }) {
        const std::string url = Fmt("https://www.ncei.noaa.gov/access/services/search/v1/data?dataset=normals-monthly-1991-2020"
            "&bbox=%.4f,%.4f,%.4f,%.4f&dataTypes=MLY-TMAX-NORMAL,MLY-TMIN-NORMAL,MLY-PRCP-NORMAL&limit=100",
            lat + pad, lon - pad, lat - pad, lon + pad);
        auto r = HttpFetch(url, {}, 120);
        if (!r.ok) { log("Weather: NOAA station search failed: " + r.error); return false; }
        CPLJSONDocument doc;
        if (!doc.LoadMemory(r.body.data(), (int)r.body.size())) continue;
        for (const CPLJSONObject& res : doc.GetRoot().GetArray("results")) {
            const CPLJSONArray st = res.GetArray("stations");
            const CPLJSONArray pts = res.GetArray("boundingPoints");
            if (st.Size() < 1 || pts.Size() < 1) continue;
            const CPLJSONArray c = pts[0].GetArray("coordinates");
            if (c.Size() < 2) continue;
            Cand k{ st[0].GetString("id"), st[0].GetString("name"), c[1].ToDouble(), c[0].ToDouble(), 0 };
            k.dist = std::hypot((k.lat - lat) * 111.0, (k.lon - lon) * 111.0 * std::cos(lat * PI / 180.0));
            cands.push_back(k);
        }
        if (!cands.empty()) break;
    }
    if (cands.empty()) { log("Weather: no NOAA normals stations near the region"); return false; }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });

    for (size_t i = 0; i < cands.size() && i < 8; ++i) {
        const Cand& c = cands[i];
        const std::string url = "https://www.ncei.noaa.gov/access/services/data/v1?dataset=normals-monthly-1991-2020&stations=" + c.id +
                                "&dataTypes=MLY-TMAX-NORMAL,MLY-TMIN-NORMAL,MLY-PRCP-NORMAL&format=json";
        auto r = HttpFetch(url, {}, 120);
        CPLJSONDocument doc;
        if (!r.ok || !doc.LoadMemory(r.body.data(), (int)r.body.size())) continue;
        const CPLJSONArray rows = doc.GetRoot().ToArray();
        double hi[12], lo[12], pr[12];
        int have = 0;
        for (const CPLJSONObject& row : rows) {
            const int m = std::atoi(row.GetString("DATE").c_str()) - 1;
            const std::string th = row.GetString("MLY-TMAX-NORMAL"), tl = row.GetString("MLY-TMIN-NORMAL"), p = row.GetString("MLY-PRCP-NORMAL");
            if (m < 0 || m > 11 || th.empty() || tl.empty() || p.empty()) continue;
            hi[m] = std::atof(th.c_str()); lo[m] = std::atof(tl.c_str()); pr[m] = std::atof(p.c_str());
            if (hi[m] < -200 || lo[m] < -200 || pr[m] < 0) continue;
            ++have;
        }
        if (have != 12) { log("Weather: " + c.name + " lacks complete normals, trying the next station"); continue; }
        CPLJSONObject root;
        root.Add("source", "NOAA NCEI U.S. Climate Normals 1991-2020 (monthly)");
        root.Add("station_id", c.id); root.Add("station_name", c.name);
        root.Add("lat", c.lat); root.Add("lon", c.lon); root.Add("distance_km", c.dist);
        CPLJSONArray months;
        for (int m = 0; m < 12; ++m) {
            CPLJSONObject o; o.Add("month", m + 1); o.Add("tmax_f", hi[m]); o.Add("tmin_f", lo[m]); o.Add("prcp_in", pr[m]);
            months.Add(o);
        }
        root.Add("months", months);
        CPLJSONDocument out; out.SetRoot(root);
        if (!out.Save((fs::path(opt.packDir) / "weather.json").string())) { log("Weather: cannot write weather.json"); return false; }
        man.Upsert({ "weather", "NOAA 1991-2020 normals: " + c.name, url, "Public domain, NOAA NCEI", "weather.json", NowIso8601(), 12 });
        log(Fmt("Weather: %s (%.1f km away)", c.name.c_str(), c.dist));
        return true;
    }
    log("Weather: no nearby station has complete temperature and precipitation normals");
    return false;
}

} // namespace

// ---------------------------------------------------------------- OSM import (GDAL OSM driver)

bool ImportOsm(const std::vector<std::string>& osmFiles, const std::string& gpkgPath, const BBox& clip, long long* featureCount, const FetchLog& log,
               bool onlyPower) {
    EnsureGdalRegistered();

    GDALDriver* drv = GetGDALDriverManager()->GetDriverByName("GPKG");
    std::unique_ptr<GDALDataset> dst(GDALDataset::Open(gpkgPath.c_str(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    if (!dst) dst.reset(drv->Create(gpkgPath.c_str(), 0, 0, 0, GDT_Unknown, nullptr));
    if (!dst) { log("OSM: cannot create " + gpkgPath); return false; }

    const std::vector<std::pair<std::string, std::vector<std::string>>> schema = {
        { "roads",     { "osm_id", "highway", "name", "surface", "bridge", "tunnel", "layer", "lanes", "maxspeed", "oneway", "foot", "access" } },
        { "buildings", { "osm_id", "building", "name", "amenity", "shop", "building:levels", "height", "addr:housenumber", "addr:street" } },
        { "landcover", { "osm_id", "landuse", "natural", "leisure", "water", "wetland", "name" } },
        { "waterways", { "osm_id", "waterway", "name", "intermittent" } },
        { "pois",      { "osm_id", "amenity", "shop", "healthcare", "name", "opening_hours" } },
        { "power",     { "osm_id", "power", "voltage", "name", "operator", "substation" } },
    };
    std::map<std::string, OGRLayer*> out;
    OGRSpatialReference srs; srs.importFromEPSG(4326); srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    for (const auto& [name, fields] : schema) {
        if (onlyPower && name != "power") continue;   // A power-only import keeps every other layer
        for (int i = 0; i < dst->GetLayerCount(); ++i)
            if (name == dst->GetLayer(i)->GetName()) { dst->DeleteLayer(i); break; }
        // power: lines, substation outlines and points together (generic geometry)
        OGRwkbGeometryType gt = name == "power" ? wkbUnknown : name == "roads" || name == "waterways" ? wkbLineString : name == "pois" ? wkbPoint : wkbMultiPolygon;
        OGRLayer* l = dst->CreateLayer(name.c_str(), &srs, gt, nullptr);
        for (const auto& f : fields) { OGRFieldDefn fd(f.c_str(), OFTString); if (l->CreateField(&fd) != OGRERR_NONE) log("OSM: cannot add field " + f); }
        out[name] = l;
    }

    OGRPolygon clipPoly;
    {
        OGRLinearRing ring;
        ring.addPoint(clip.minLon, clip.minLat); ring.addPoint(clip.maxLon, clip.minLat);
        ring.addPoint(clip.maxLon, clip.maxLat); ring.addPoint(clip.minLon, clip.maxLat); ring.closeRings();
        clipPoly.addRing(&ring);
    }
    std::map<std::string, long long> counts;
    std::set<std::string> seen;   // "<layer>/<osm id>": features on tile borders appear in several tiles
    long long duplicates = 0;
    dst->StartTransaction();
    std::map<std::string, std::string> tags;
    const char* osmDrivers[] = { "OSM", nullptr };
    for (const auto& osmFile : osmFiles) {
    log("OSM: importing " + osmFile);
    std::unique_ptr<GDALDataset> src(GDALDataset::Open(osmFile.c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY, osmDrivers));
    if (!src) { log("OSM: cannot open " + osmFile + " (" + CPLGetLastErrorMsg() + ")"); dst->RollbackTransaction(); return false; }
    for (int i = 0; i < src->GetLayerCount(); ++i) src->GetLayer(i)->SetSpatialFilter(&clipPoly);
    // The OSM driver must be read interleaved across its layers.
    for (;;) {
        OGRLayer* srcLayer = nullptr;
        std::unique_ptr<OGRFeature> f(src->GetNextFeature(&srcLayer, nullptr, nullptr, nullptr));
        if (!f) break;
        const std::string ln = srcLayer->GetName();
        tags = ParseHstore(f->GetFieldAsString("other_tags"));
        const OGRFeatureDefn* d = f->GetDefnRef();
        for (int i = 0; i < d->GetFieldCount(); ++i) {
            const char* n = d->GetFieldDefn(i)->GetNameRef();
            if (std::string(n) != "other_tags" && f->IsFieldSetAndNotNull(i)) tags[n] = f->GetFieldAsString(i);
        }
        if (ln == "multipolygons" && tags.count("osm_way_id") && !tags.count("osm_id")) tags["osm_id"] = "w" + tags["osm_way_id"];
        auto has = [&](const char* k) { return tags.count(k) && !tags[k].empty(); };

        // A feature can go to two layers: a substation drawn as a building is both.
        std::vector<std::string> targets;
        if (has("power")) {
            const std::string& p = tags["power"];
            const bool line = p == "line" || p == "minor_line" || p == "cable";
            const bool site = p == "substation" || p == "plant" || p == "generator" || p == "transformer";
            if ((ln == "lines" && line) || ((ln == "points" || ln == "multipolygons") && site)) targets.push_back("power");
        }
        if (!onlyPower) {
            if (ln == "lines" && has("highway")) targets.push_back("roads");
            else if (ln == "lines" && has("waterway")) targets.push_back("waterways");
            else if (ln == "multipolygons" && has("building")) targets.push_back("buildings");
            else if (ln == "multipolygons" && (has("landuse") || has("natural") || has("leisure"))) targets.push_back("landcover");
            else if (ln == "points" && (has("amenity") || has("shop") || has("healthcare"))) targets.push_back("pois");
        }
        if (targets.empty() || !f->GetGeometryRef()) continue;
        for (const std::string& target : targets) {
        if (osmFiles.size() > 1 && has("osm_id") && !seen.insert(target + "/" + tags["osm_id"]).second) { ++duplicates; continue; }

        OGRLayer* l = out[target];
        OGRFeature nf(l->GetLayerDefn());
        OGRFeatureDefn* od = l->GetLayerDefn();
        for (int i = 0; i < od->GetFieldCount(); ++i) {
            auto it = tags.find(od->GetFieldDefn(i)->GetNameRef());
            if (it != tags.end()) nf.SetField(i, it->second.c_str());
        }
        OGRGeometry* g = f->GetGeometryRef()->clone();
        if (target == "buildings" || target == "landcover") g = OGRGeometryFactory::forceToMultiPolygon(g);
        nf.SetGeometryDirectly(g);
        if (l->CreateFeature(&nf) == OGRERR_NONE) ++counts[target];
        }
    }
    }
    dst->CommitTransaction();
    if (duplicates) log(Fmt("OSM: %lld duplicates from overlapping tiles skipped", duplicates));
    long long total = 0;
    std::string summary;
    for (const auto& [k, v] : counts) { total += v; summary += Fmt(" %s %lld", k.c_str(), v); }
    log("OSM:" + summary);
    if (featureCount) *featureCount = total;
    return onlyPower ? true : counts["roads"] > 0;
}

// ---------------------------------------------------------------- MFC CSV import

bool ImportCsv(const std::string& roadsCsv, const std::string& envCsv, const std::string& buildingsCsv,
               const FetchOptions& region, const FetchLog& log) {
    EnsureGdalRegistered();
    std::error_code ec;
    fs::create_directories(region.packDir, ec);
    Manifest man;
    std::string err;
    if (!man.Load(region.packDir, &err)) {
        if (region.radiusMeters <= 0) { log("New pack: give --lat, --lon and --radius (the MFC app's centre and radius)"); return false; }
        man.created = NowIso8601();
    }
    if (region.radiusMeters > 0) {
        man.centerLat = region.lat; man.centerLon = region.lon; man.radiusMeters = region.radiusMeters;
        man.bbox = BoxAround(region.lat, region.lon, region.radiusMeters);
    }
    if (!region.name.empty()) man.name = region.name;
    if (man.name.empty()) man.name = fs::path(region.packDir).filename().string();

    const std::string gpkg = (fs::path(region.packDir) / "vector.gpkg").string();
    GDALDriver* drv = GetGDALDriverManager()->GetDriverByName("GPKG");
    std::unique_ptr<GDALDataset> dst(GDALDataset::Open(gpkg.c_str(), GDAL_OF_VECTOR | GDAL_OF_UPDATE));
    if (!dst) dst.reset(drv->Create(gpkg.c_str(), 0, 0, 0, GDT_Unknown, nullptr));
    if (!dst) { log("CSV: cannot create " + gpkg); return false; }
    OGRSpatialReference srs; srs.importFromEPSG(4326); srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);

    SimCsvFeatureSource csv(roadsCsv, envCsv, buildingsCsv);
    struct Spec { SimLayer layer; const char* name; OGRwkbGeometryType type; std::vector<const char*> fields; };
    const Spec specs[] = {
        { SimLayer::Roads, "roads", wkbLineString, { "highway", "name" } },
        { SimLayer::LandCover, "landcover", wkbMultiPolygon, { "landuse", "natural" } },
        { SimLayer::Buildings, "buildings", wkbMultiPolygon, { "building", "name", "amenity" } },
    };
    long long total = 0;
    dst->StartTransaction();
    for (const Spec& sp : specs) {
        for (int i = 0; i < dst->GetLayerCount(); ++i)
            if (std::string(sp.name) == dst->GetLayer(i)->GetName()) { dst->DeleteLayer(i); break; }
        // Roads may be MULTILINESTRING in the CSV: store them as generic geometries rather than forcing a type.
        OGRLayer* l = dst->CreateLayer(sp.name, &srs, sp.layer == SimLayer::Roads ? wkbUnknown : sp.type, nullptr);
        if (!l) { log(std::string("CSV: cannot create layer ") + sp.name); dst->RollbackTransaction(); return false; }
        for (const char* fn : sp.fields) { OGRFieldDefn fd(fn, OFTString); if (l->CreateField(&fd) != OGRERR_NONE) { dst->RollbackTransaction(); return false; } }
        long long n = 0, bad = 0;
        csv.ForEach(sp.layer, [&](const std::string& wkt, const SimTags& tags) {
            OGRGeometry* g = nullptr;
            if (OGRGeometryFactory::createFromWkt(wkt.c_str(), &srs, &g) != OGRERR_NONE || !g) { ++bad; return; }
            if (sp.type == wkbMultiPolygon) g = OGRGeometryFactory::forceToMultiPolygon(g);
            OGRFeature f(l->GetLayerDefn());
            for (const char* fn : sp.fields) if (!tags[fn].empty()) f.SetField(fn, tags[fn].c_str());
            f.SetGeometryDirectly(g);
            if (l->CreateFeature(&f) == OGRERR_NONE) ++n; else ++bad;
        });
        log(Fmt("CSV: %s %lld features%s", sp.name, n, bad ? Fmt(" (%lld unreadable)", bad).c_str() : ""));
        total += n;
    }
    dst->CommitTransaction();
    man.Upsert({ "osm", "OpenStreetMap (imported from MFC CSV exports)", fs::absolute(roadsCsv).parent_path().string(),
                 "\u00A9 OpenStreetMap contributors, ODbL 1.0 (https://www.openstreetmap.org/copyright)", "", NowIso8601(), total });
    if (!man.Save(region.packDir, &err)) { log(err); return false; }
    return total > 0;
}

// ---------------------------------------------------------------- Driver

bool FetchRegion(const FetchOptions& opt, const FetchLog& log) {
    EnsureGdalRegistered();
    CPLSetConfigOption("GDAL_HTTP_USERAGENT", kUserAgent);
    std::error_code ec;
    fs::create_directories(opt.packDir, ec);

    Manifest man;
    std::string err;
    const bool existing = man.Load(opt.packDir, &err);
    if (!existing || opt.radiusMeters > 0) {
        if (opt.radiusMeters <= 0) { log("No pack at " + opt.packDir + ": give --lat, --lon and --radius"); return false; }
        if (existing && (std::abs(man.centerLat - opt.lat) > 1e-9 || std::abs(man.centerLon - opt.lon) > 1e-9 || man.radiusMeters != opt.radiusMeters)) {
            log("Region changed: refetching every source");
            man.sources.clear();
        }
        man.centerLat = opt.lat; man.centerLon = opt.lon; man.radiusMeters = opt.radiusMeters;
        man.bbox = BoxAround(opt.lat, opt.lon, opt.radiusMeters);
        if (man.created.empty()) man.created = NowIso8601();
    }
    if (!opt.name.empty()) man.name = opt.name;
    if (man.name.empty()) man.name = fs::path(opt.packDir).filename().string();
    const bool regionChanged = man.sources.empty();

    bool ok = true;
    std::set<std::string> fetchedNow;
    auto run = [&](const char* id, auto fn) {
        if (!opt.sources.count(id)) return;
        // Jobs live in the census layer, so new census blocks need their jobs filled in again.
        const bool dependsOnFresh = std::string(id) == "jobs" && fetchedNow.count("census");
        if (!opt.refresh && !regionChanged && !dependsOnFresh && man.Find(id)) { log(std::string(id) + ": already in pack (use --refresh to download again)"); return; }
        if (fn(opt, man.bbox, man, log)) fetchedNow.insert(id); else ok = false;
        man.Save(opt.packDir, &err);   // Save after each source so a later failure keeps earlier work
    };
    // OSM first: it creates vector.gpkg (census adds a layer to it).
    run("osm", FetchOsm);
    run("dem", FetchDem);
    run("landcover", FetchLandCover);
    run("census", FetchCensus);
    run("jobs", FetchJobs);
    run("weather", FetchWeather);
    run("power", FetchPower);
    if (!man.Save(opt.packDir, &err)) { log(err); return false; }
    return ok;
}

} // namespace gisdata
