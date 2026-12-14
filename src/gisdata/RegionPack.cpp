#include "RegionPack.h"
#include "Platform.h"
#include "SimTypes.h"

#include <cpl_conv.h>
#include <cpl_json.h>
#include <gdal_priv.h>
#include <ogr_srs_api.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <system_error>

namespace fs = std::filesystem;

namespace gisdata {

void EnsureGdalRegistered() {
    static std::once_flag once;
    std::call_once(once, [] {
        // Data files GDAL and PROJ read at run time (osmconf.ini for the OSM reader, proj.db for EPSG codes). A
        // Windows build copies them beside the programs (gdal-data/, proj-data/); elsewhere the system install
        // has them where GDAL looks. GDAL_DATA / PROJ_DATA set by the user still win.
        const std::string dir = ExecutableDir();
        if (!dir.empty()) {
            const fs::path base(std::u8string(dir.begin(), dir.end()));
            std::error_code ec;
            if (!CPLGetConfigOption("GDAL_DATA", nullptr) && fs::exists(base / "gdal-data" / "osmconf.ini", ec))
                CPLSetConfigOption("GDAL_DATA", (dir + "/gdal-data").c_str());
            if (!std::getenv("PROJ_DATA") && !std::getenv("PROJ_LIB") && fs::exists(base / "proj-data" / "proj.db", ec)) {
                const std::string proj = dir + "/proj-data";
                const char* const paths[] = { proj.c_str(), nullptr };
                OSRSetPROJSearchPaths(paths);
            }
        }
        GDALAllRegister();
    });
}

BBox BoxAround(double lat, double lon, double radiusMeters) {
    // Same equirectangular approximation as SimWorldLoader::GeoToMeters, so the pack covers the sim square
    // exactly (plus a small margin for features crossing the edge).
    const double margin = 1.02;
    double dLat = radiusMeters * margin / METERS_PER_DEG_LAT;
    double dLon = radiusMeters * margin / (METERS_PER_DEG_LAT * std::cos(lat * PI / 180.0));
    return { lon - dLon, lat - dLat, lon + dLon, lat + dLat };
}

std::string NowIso8601() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

// ---------------------------------------------------------------- Manifest

const SourceInfo* Manifest::Find(const std::string& id) const {
    for (const auto& s : sources) if (s.id == id) return &s;
    return nullptr;
}

void Manifest::Upsert(const SourceInfo& s) {
    for (auto& x : sources) if (x.id == s.id) { x = s; return; }
    sources.push_back(s);
}

bool Manifest::Load(const std::string& packDir, std::string* error) {
    CPLJSONDocument doc;
    const std::string path = (fs::path(packDir) / "manifest.json").string();
    if (!fs::exists(path) || !doc.Load(path)) { if (error) *error = "Cannot read " + path; return false; }
    CPLJSONObject root = doc.GetRoot();
    version = root.GetInteger("version", 1);
    name = root.GetString("name");
    centerLat = root.GetDouble("center/lat");
    centerLon = root.GetDouble("center/lon");
    radiusMeters = root.GetDouble("radius_m");
    bbox = { root.GetDouble("bbox/min_lon"), root.GetDouble("bbox/min_lat"), root.GetDouble("bbox/max_lon"), root.GetDouble("bbox/max_lat") };
    created = root.GetString("created");
    sources.clear();
    for (const CPLJSONObject& o : root.GetArray("sources")) {
        SourceInfo s;
        s.id = o.GetString("id"); s.name = o.GetString("name"); s.url = o.GetString("url");
        s.license = o.GetString("license"); s.file = o.GetString("file"); s.fetched = o.GetString("fetched");
        s.features = o.GetLong("features", -1);
        sources.push_back(s);
    }
    if (radiusMeters <= 0) { if (error) *error = path + ": missing radius_m"; return false; }
    return true;
}

bool Manifest::Save(const std::string& packDir, std::string* error) const {
    CPLJSONObject root;
    root.Add("format", "CrossPlatformZombies region pack");
    root.Add("version", version);
    root.Add("name", name);
    CPLJSONObject c; c.Add("lat", centerLat); c.Add("lon", centerLon); root.Add("center", c);
    root.Add("radius_m", radiusMeters);
    CPLJSONObject b;
    b.Add("min_lon", bbox.minLon); b.Add("min_lat", bbox.minLat); b.Add("max_lon", bbox.maxLon); b.Add("max_lat", bbox.maxLat);
    root.Add("bbox", b);
    root.Add("created", created);
    CPLJSONArray arr;
    for (const auto& s : sources) {
        CPLJSONObject o;
        o.Add("id", s.id); o.Add("name", s.name); o.Add("url", s.url); o.Add("license", s.license);
        o.Add("file", s.file); o.Add("fetched", s.fetched);
        if (s.features >= 0) o.Add("features", (GInt64)s.features);
        arr.Add(o);
    }
    root.Add("sources", arr);
    CPLJSONDocument doc;
    doc.SetRoot(root);
    const std::string path = (fs::path(packDir) / "manifest.json").string();
    if (!doc.Save(path)) { if (error) *error = "Cannot write " + path; return false; }
    return true;
}

// ---------------------------------------------------------------- RegionPackSource

static const char* LayerName(SimLayer layer) {
    switch (layer) {
    case SimLayer::Roads: return "roads";
    case SimLayer::LandCover: return "landcover";
    case SimLayer::Buildings: return "buildings";
    case SimLayer::CensusBlocks: return "census_blocks";
    case SimLayer::Pois: return "pois";
    case SimLayer::Power: return "power";
    }
    return "";
}

bool RegionPackSource::HasLayer(SimLayer layer) const {
    EnsureGdalRegistered();
    const std::string path = (fs::path(m_Dir) / "vector.gpkg").string();
    std::unique_ptr<GDALDataset> ds(GDALDataset::Open(path.c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    return ds && ds->GetLayerByName(LayerName(layer)) != nullptr;
}

bool RegionPackSource::GetClimateNormals(SimClimateNormals& out) const {
    const std::string path = (fs::path(m_Dir) / "weather.json").string();
    if (!fs::exists(path)) return false;
    CPLJSONDocument doc;
    if (!doc.Load(path)) return false;
    const CPLJSONObject root = doc.GetRoot();
    out.Station = root.GetString("station_name");
    out.Lat = root.GetDouble("lat"); out.Lon = root.GetDouble("lon");
    const CPLJSONArray months = root.GetArray("months");
    if (months.Size() != 12) return false;
    for (int m = 0; m < 12; ++m) {
        out.HighF[m] = months[m].GetDouble("tmax_f", -999);
        out.LowF[m] = months[m].GetDouble("tmin_f", -999);
        out.PrecipIn[m] = months[m].GetDouble("prcp_in", -999);
        if (out.HighF[m] < -100 || out.LowF[m] < -100 || out.PrecipIn[m] < 0) return false;
    }
    return true;
}

RegionPackSource::RegionPackSource(std::string packDir) : m_Dir(std::move(packDir)) {}

std::shared_ptr<RegionPackSource> RegionPackSource::Open(const std::string& packDir, std::string* error) {
    auto src = std::make_shared<RegionPackSource>(packDir);
    if (!src->m_Manifest.Load(packDir, error)) return nullptr;
    if (!fs::exists(fs::path(packDir) / "vector.gpkg")) {
        if (error) *error = packDir + " has no vector.gpkg (run zsim fetch first)";
        return nullptr;
    }
    return src;
}

void RegionPackSource::ForEach(SimLayer layer, const SimFeatureVisitor& visit) {
    EnsureGdalRegistered();
    const std::string path = (fs::path(m_Dir) / "vector.gpkg").string();
    std::unique_ptr<GDALDataset> ds(GDALDataset::Open(path.c_str(), GDAL_OF_VECTOR | GDAL_OF_READONLY));
    if (!ds) return;
    const char* layerName = LayerName(layer);
    OGRLayer* lyr = ds->GetLayerByName(layerName);
    if (!lyr) return;

    OGRFeatureDefn* defn = lyr->GetLayerDefn();
    std::vector<std::pair<int, std::string>> fields;
    for (int i = 0; i < defn->GetFieldCount(); ++i)
        fields.emplace_back(i, defn->GetFieldDefn(i)->GetNameRef());

    SimTags tags;
    std::string wkt;
    lyr->ResetReading();
    for (auto& feat : *lyr) {
        const OGRGeometry* g = feat->GetGeometryRef();
        if (!g) continue;
        tags.Clear();
        for (const auto& [idx, name] : fields)
            if (feat->IsFieldSetAndNotNull(idx)) tags.Set(name, feat->GetFieldAsString(idx));
        wkt = g->exportToWkt();
        visit(wkt, tags);
    }
}

std::string RegionPackSource::CachePath() const {
    return (fs::path(m_Dir) / "cache" / "world.bin").string();
}

std::string RegionPackSource::CacheKey() const {
    std::string k;
    for (const auto& s : m_Manifest.sources) k += s.id + "@" + s.fetched + "#" + std::to_string(s.features) + ";";
    std::error_code ec;
    for (const char* f : { "vector.gpkg", "dem.tif" }) {
        auto p = fs::path(m_Dir) / f;
        k += std::string(f) + "=" + std::to_string(fs::exists(p, ec) ? (long long)fs::file_size(p, ec) : -1) + ";";
    }
    return k;
}

bool RegionPackSource::FillElevation(const SimParams& params, std::vector<GridNode>& grid) {
    EnsureGdalRegistered();
    const std::string path = (fs::path(m_Dir) / "dem.tif").string();
    if (!fs::exists(path) || grid.empty()) return false;
    std::unique_ptr<GDALDataset> ds(GDALDataset::Open(path.c_str(), GDAL_OF_RASTER | GDAL_OF_READONLY));
    if (!ds) return false;
    double gt[6];
    if (ds->GetGeoTransform(gt) != CE_None || gt[2] != 0.0 || gt[4] != 0.0) return false;
    const int w = ds->GetRasterXSize(), h = ds->GetRasterYSize();
    GDALRasterBand* band = ds->GetRasterBand(1);
    std::vector<float> z((size_t)w * h);
    if (band->RasterIO(GF_Read, 0, 0, w, h, z.data(), w, h, GDT_Float32, 0, 0) != CE_None) return false;
    int hasNoData = 0;
    const double noData = band->GetNoDataValue(&hasNoData);

    auto sample = [&](double lon, double lat, float& out) {
        double px = (lon - gt[0]) / gt[1] - 0.5, py = (lat - gt[3]) / gt[5] - 0.5;
        int x0 = (int)std::floor(px), y0 = (int)std::floor(py);
        if (x0 < 0 || y0 < 0 || x0 + 1 >= w || y0 + 1 >= h) return false;
        double fx = px - x0, fy = py - y0;
        const float* r0 = &z[(size_t)y0 * w + x0];
        const float* r1 = r0 + w;
        float v[4] = { r0[0], r0[1], r1[0], r1[1] };
        for (float f : v) if ((hasNoData && f == (float)noData) || !std::isfinite(f) || f < -1000.f) return false;
        out = (float)((v[0] * (1 - fx) + v[1] * fx) * (1 - fy) + (v[2] * (1 - fx) + v[3] * fx) * fy);
        return true;
    };

    // Cell centres in sim metres -> lon/lat (inverse of SimWorldLoader::GeoToMeters).
    const int gs = (int)std::sqrt((double)grid.size());
    const double cell = params.RadiusMeters * 2.0 / gs;
    const double mPerDegLon = METERS_PER_DEG_LAT * std::cos(params.CenterLat * PI / 180.0);
    long filled = 0;
    for (int gy = 0; gy < gs; ++gy) {
        const double y = -params.RadiusMeters + (gy + 0.5) * cell;
        const double lat = params.CenterLat + y / METERS_PER_DEG_LAT;
        for (int gx = 0; gx < gs; ++gx) {
            const double x = -params.RadiusMeters + (gx + 0.5) * cell;
            float e;
            if (sample(params.CenterLon + x / mPerDegLon, lat, e)) { grid[(size_t)gy * gs + gx].Elevation = e; ++filled; }
        }
    }
    return filled > 0;
}

} // namespace gisdata
