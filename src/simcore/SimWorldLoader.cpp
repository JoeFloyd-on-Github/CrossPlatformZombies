#include "SimWorldLoader.h"
#include "SimConstants.h"
#include <fstream>
#include <sstream>
#include <cmath>
#include <algorithm>
#include <cstdlib> // Required for std::strtod
#include <cctype>  // Required for std::isspace
#include <cstdio>

static int TerrainPriority(TerrainType t);

void SimWorldLoader::LoadEnvironment(SimFeatureSource& source, const SimParams& params, std::vector<GridNode>* grid, std::vector<SimLandCover>* shapes) {
    source.ForEach(SimLayer::LandCover, [&](const std::string& wkt, const SimTags& tags) {
        const std::string& landuse = tags["landuse"];
        const std::string& natural = tags["natural"];

        // Map OSM tags to terrain + vegetation density (0 = bare, 1 = dense woods).
        // The old code matched "forest"/"residential" against the natural column, which never occur there.
        TerrainType type = FIELD; double veg = 0.2; bool known = true;
        if (natural == "water" || landuse == "basin" || landuse == "reservoir") { type = WATER; veg = 0.0; }
        else if (natural == "wetland") { type = WETLAND; veg = 0.6; }
        else if (natural == "wood" || landuse == "forest") { type = FOREST; veg = 0.9; }
        else if (natural == "scrub" || natural == "shrubbery" || natural == "heath") { type = FOREST; veg = 0.6; }
        else if (natural == "sand" || natural == "beach" || natural == "shingle") { type = SAND; veg = 0.05; }
        else if (natural == "bare_rock") { type = ROCK; veg = 0.0; }
        else if (natural == "grassland" || natural == "grass" || landuse == "grass" || landuse == "meadow" ||
                 landuse == "greenery" || landuse == "village_green" || landuse == "recreation_ground") { type = GRASS; veg = 0.3; }
        else if (landuse == "cemetery") { type = T_CEMETERY; veg = 0.3; }
        else if (landuse == "residential") { type = T_RESIDENTIAL; veg = 0.15; }
        else if (landuse == "retail") { type = T_COMMERCIAL; veg = 0.05; }
        else if (landuse == "industrial" || landuse == "depot" || landuse == "military") { type = T_INDUSTRIAL; veg = 0.05; }
        else if (landuse == "farmyard") { type = FIELD; veg = 0.2; }
        else known = false;
        if (!known) return;

        for (const auto& rings : ParseWKT_PolygonsWithHoles(wkt, params)) {
            if (grid) FillGridPolygon(rings, type, veg, params, *grid);
            if (shapes) {
                SimLandCover shape = BuildSplineShape(rings, type);
                if (!shape.RingCounts.empty()) shapes->push_back(std::move(shape));
            }
        }
    });
    // Draw low-priority cover first so water etc. ends up on top, matching the grid's priority rules.
    if (shapes) std::stable_sort(shapes->begin(), shapes->end(),
        [](const SimLandCover& a, const SimLandCover& b) { return a.Priority < b.Priority; });
}

// Parses POLYGON / MULTIPOLYGON WKT keeping rings grouped per polygon. The ring nesting depth is the depth
// at which the first coordinate appears (2 for POLYGON, 3 for MULTIPOLYGON); a ')' one level above it
// ends a polygon.
std::vector<std::vector<SimPolygon>> SimWorldLoader::ParseWKT_PolygonsWithHoles(const std::string& wkt, const SimParams& params) {
    std::vector<std::vector<SimPolygon>> polygons;
    std::vector<SimPolygon> currentRings;
    SimPolygon ring;
    int depth = 0, ringDepth = -1;
    const char* p = wkt.c_str();
    while (*p) {
        const char c = *p;
        if (c == '(') { ++depth; ++p; continue; }
        if (c == ')') {
            if (depth == ringDepth) {
                if (ring.size() >= 3) currentRings.push_back(std::move(ring));
                ring = SimPolygon();
            }
            else if (depth == ringDepth - 1) {
                if (!currentRings.empty()) polygons.push_back(std::move(currentRings));
                currentRings.clear();
            }
            --depth; ++p; continue;
        }
        if (depth > 0 && (c == '-' || c == '.' || std::isdigit((unsigned char)c))) {
            char* end;
            double x = std::strtod(p, &end);
            if (end == p) { ++p; continue; }
            p = end;
            double y = std::strtod(p, &end);
            if (end == p) continue;
            p = end;
            if (ringDepth < 0) ringDepth = depth;
            ring.push_back(GeoToMeters(y, x, params));
            continue;
        }
        ++p;
    }
    if (ring.size() >= 3) currentRings.push_back(std::move(ring));
    if (!currentRings.empty()) polygons.push_back(std::move(currentRings));
    return polygons;
}

// Precomputes a smooth closed outline for each ring: a Catmull-Rom spline through the ring's vertices,
// converted to cubic Bezier segments so GDI can draw (and fill) it exactly at any zoom. Tangents are
// limited to a third of each edge so sharp corners don't overshoot or loop.
SimLandCover SimWorldLoader::BuildSplineShape(const std::vector<SimPolygon>& rings, TerrainType type) {
    SimLandCover shape;
    shape.Type = type;
    shape.Priority = TerrainPriority(type);
    shape.MinX = shape.MinY = 1e300; shape.MaxX = shape.MaxY = -1e300;

    for (const SimPolygon& raw : rings) {
        // Drop the repeated closing vertex WKT includes.
        size_t n = raw.size();
        if (n >= 2 && raw[0].x == raw[n - 1].x && raw[0].y == raw[n - 1].y) --n;
        if (n < 3) continue;
        auto P = [&](long long i) -> const SimPoint& { return raw[(size_t)(((i % (long long)n) + (long long)n) % (long long)n)]; };

        const size_t start = shape.Bezier.size();
        shape.Bezier.push_back(P(0));
        for (size_t i = 0; i < n; ++i) {
            const SimPoint& p0 = P((long long)i);
            const SimPoint& p1 = P((long long)i + 1);
            const SimPoint& pm = P((long long)i - 1);
            const SimPoint& p2 = P((long long)i + 2);
            const double edge = std::hypot(p1.x - p0.x, p1.y - p0.y);
            auto limited = [edge](double tx, double ty, SimPoint& out) {
                double len = std::hypot(tx, ty), cap = edge / 3.0;
                if (len > cap && len > 0.0) { tx *= cap / len; ty *= cap / len; }
                out = { tx, ty };
            };
            SimPoint t0, t1;
            limited((p1.x - pm.x) / 6.0, (p1.y - pm.y) / 6.0, t0);
            limited((p2.x - p0.x) / 6.0, (p2.y - p0.y) / 6.0, t1);
            shape.Bezier.push_back({ p0.x + t0.x, p0.y + t0.y });
            shape.Bezier.push_back({ p1.x - t1.x, p1.y - t1.y });
            shape.Bezier.push_back(p1);
        }
        shape.RingCounts.push_back((int)(shape.Bezier.size() - start));
        for (size_t i = start; i < shape.Bezier.size(); ++i) {
            const SimPoint& b = shape.Bezier[i];
            shape.MinX = (std::min)(shape.MinX, b.x); shape.MaxX = (std::max)(shape.MaxX, b.x);
            shape.MinY = (std::min)(shape.MinY, b.y); shape.MaxY = (std::max)(shape.MaxY, b.y);
        }
    }
    return shape;
}

/*
void SimWorldLoader::LoadRoads(const std::string& filename, const SimParams& params, std::vector<SimRoad>& roads, std::vector<GridNode>& grid) {
    std::ifstream file(filename);
    if (!file.is_open()) return;
    std::string line; std::getline(file, line);
    while (std::getline(file, line)) {
        auto row = ParseCSVLine(line);
        if (row.size() < 5) continue;

        std::string wkt = row[0];
        std::string highway = row[4];
        std::string name = (row.size() > 6) ? row[6] : "";

        RoadType rType = LOCAL;
        if (highway == "motorway") rType = INTERSTATE;
        else if (highway == "trunk") rType = TRUNK;
        else if (highway == "primary") rType = PRIMARY;
        else if (highway == "secondary") rType = SECONDARY;
        else if (highway == "tertiary") rType = TERTIARY;
        else if (highway == "service") rType = SERVICE;

        auto polys = ParseWKT_MultiPolygon(wkt, params);
        for (auto& seg : polys) {
            if (seg.size() > 1) {
                SimRoad r;
                r.geometry = seg;
                r.type = rType;
                r.name = name;
                roads.push_back(r);

                double lx = -9e9, ly = -9e9;
                for (auto& p : seg) {
                    if (lx != -9e9) PaintRoadLine(lx, ly, p.x, p.y, params, grid);
                    lx = p.x; ly = p.y;
                }
            }
        }
    }
}*/

void SimWorldLoader::LoadRoads(SimFeatureSource& source, const SimParams& params, std::vector<SimRoad>& roads, std::vector<GridNode>& grid) {
    // PRE-CALCULATE GRID METRICS ONCE
    // This removes the std::sqrt overhead from the inner loop
    int gridSizeInt = 0;
    double cellSize = 0.0;
    if (!grid.empty()) {
        gridSizeInt = (int)std::sqrt((double)grid.size());
        if (gridSizeInt > 0) {
            cellSize = (params.RadiusMeters * 2.0) / gridSizeInt;
        }
    }

    // Reserve memory to prevent reallocations
    // 50,000 is a reasonable heuristic for a typical OSM export; resize happens auto if exceeded
    roads.reserve(50000);

    source.ForEach(SimLayer::Roads, [&](const std::string& wkt, const SimTags& tags) {
        const std::string& highway = tags["highway"];
        const std::string& name = tags["name"];

        // Fast Type Checking (Character checks are faster than string compares)
        RoadType rType = LOCAL;
        if (!highway.empty()) {
            char c = highway[0];
            if (c == 'm') { if (highway == "motorway") rType = INTERSTATE; }
            else if (c == 't') {
                if (highway == "trunk") rType = TRUNK;
                else if (highway == "tertiary") rType = TERTIARY;
            }
            else if (c == 'p') { if (highway == "primary") rType = PRIMARY; }
            else if (c == 's') {
                if (highway == "secondary") rType = SECONDARY;
                else if (highway == "service") rType = SERVICE;
                else if (highway == "steps") rType = PATH;
            }
            if (highway == "footway" || highway == "path" || highway == "track" || highway == "cycleway" ||
                highway == "bridleway" || highway == "pedestrian") rType = PATH;
        }

        auto polys = ParseWKT_MultiPolygon(wkt, params);

        for (auto& seg : polys) {
            if (seg.size() > 1) {
                SimRoad r;
                // OPTIMIZATION: Move the vector instead of copying it [cite: 195]
                r.geometry = std::move(seg);
                r.type = rType;
                r.name = name;

                // OPTIMIZATION: Move the road object into the vector
                roads.push_back(std::move(r));

                // Paint the road onto the grid
                if (gridSizeInt > 0) {
                    // Access geometry from the BACK of the vector (where we just moved it)
                    const auto& currentSeg = roads.back().geometry;
                    double lx = -9e9, ly = -9e9;
                    for (const auto& p : currentSeg) {
                        if (lx != -9e9) {
                            // Pass pre-calculated metrics
                            PaintRoadLine(lx, ly, p.x, p.y, params, grid, gridSizeInt, cellSize);
                        }
                        lx = p.x; ly = p.y;
                    }
                }
            }
        }
    });
}


void SimWorldLoader::LoadBuildings(SimFeatureSource& source, const SimParams& params, std::vector<SimBuilding>& buildings, std::vector<GridNode>& grid) {
    source.ForEach(SimLayer::Buildings, [&](const std::string& wkt, const SimTags& tags) {
        const std::string& building = tags["building"];
        const std::string& name = tags["name"];
        const std::string& amenity = tags["amenity"];
        const std::string& shop = tags["shop"];
        // OSM building:levels / height (metres, possibly with a unit); 0 when absent or unparseable.
        const double levels = std::atof(tags["building:levels"].c_str());
        double height = std::atof(tags["height"].c_str());
        if (height <= 0 && levels > 0) height = levels * 3.2;

        auto polys = ParseWKT_MultiPolygon(wkt, params);
        for (const auto& poly : polys) {
            SimBuilding b;
            b.geometry = poly;
            ComputeFootprint(poly, b.CenterX, b.CenterY, b.Area);
            ClassifyBuilding(building, amenity, name, b);
            // Untyped buildings in residential land use are homes: houses when small, apartments when large
            // (e.g. Las Vegas maps most apartment blocks as building=yes inside landuse=residential).
            b.Untyped = (building.empty() || building == "yes") && amenity.empty() && tags["shop"].empty();
            if (b.Untyped && !grid.empty()) {
                const int gs = (int)std::sqrt((double)grid.size());
                const double cell = params.RadiusMeters * 2.0 / gs;
                const int gx = (int)((b.CenterX + params.RadiusMeters) / cell), gy = (int)((b.CenterY + params.RadiusMeters) / cell);
                if (gx >= 0 && gy >= 0 && gx < gs && gy < gs && grid[(size_t)gy * gs + gx].Terrain == T_RESIDENTIAL && b.Area >= YARD_BUILDING_MAX_AREA)
                    b.type = APARTMENT;
            }
            if (!shop.empty() && b.type != SCHOOL) { if (b.type != COMMERCIAL) b.type = COMMERCIAL; b.IsShop = true; }
            b.HeightM = std::clamp(height, 0.0, 400.0);
            if (levels >= 1) b.Floors = (int)std::lround(std::min(levels, 120.0));
            b.Poi = PoiKindFor(amenity, shop, tags["healthcare"]);
            b.HouseNumber = tags["addr:housenumber"];
            b.Street = tags["addr:street"];

            if (b.type == SINGLE_FAMILY) { b.MaxOccupants = 5; b.HouseholdCapacity = 1; }
            else if (b.type == APARTMENT) {
                b.MaxOccupants = 100;
                b.HouseholdCapacity = (std::max)(2, (int)(b.Area * 3.0 / 90.0));   // ~3 floors, ~90 m^2 per unit
            }
            else if (b.type == OUTBUILDING) b.MaxOccupants = 2;
            else b.MaxOccupants = 20;

            buildings.push_back(b);
            int bIdx = (int)buildings.size() - 1;
            RasterizeBuilding(poly, b.type, params, bIdx, grid);
        }
    });
}

// Centroid and area of a footprint (shoelace formula; falls back to the vertex average for degenerate shapes).
void SimWorldLoader::ComputeFootprint(const SimPolygon& poly, double& cx, double& cy, double& area) {
    cx = cy = area = 0.0;
    if (poly.empty()) return;
    double a2 = 0.0, sx = 0.0, sy = 0.0;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        double cross = poly[j].x * poly[i].y - poly[i].x * poly[j].y;
        a2 += cross; sx += (poly[j].x + poly[i].x) * cross; sy += (poly[j].y + poly[i].y) * cross;
    }
    if (std::abs(a2) > 1e-6) { cx = sx / (3.0 * a2); cy = sy / (3.0 * a2); area = std::abs(a2) * 0.5; }
    else {
        for (const auto& p : poly) { cx += p.x; cy += p.y; }
        cx /= poly.size(); cy /= poly.size();
    }
}

static bool Contains(const std::string& haystackLower, const char* needle) { return haystackLower.find(needle) != std::string::npos; }

// Maps OSM building/amenity tags (and the name, for school levels) to how people use the building.
// Untyped "yes" buildings are split by size: small ones are houses, large ones workplaces.
void SimWorldLoader::ClassifyBuilding(const std::string& building, const std::string& amenity, const std::string& name, SimBuilding& b) {
    std::string n = name;
    std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return (char)std::tolower(c); });

    const bool schoolTag = amenity == "school" || amenity == "kindergarten" || amenity == "childcare" || amenity == "college" ||
        amenity == "university" || building == "school" || building == "kindergarten" || building == "college" || building == "university";
    if (schoolTag) {
        b.type = SCHOOL;
        if (amenity == "college" || amenity == "university" || building == "college" || building == "university" ||
            Contains(n, "university") || Contains(n, "college")) b.SchoolLevel = SCHOOL_COLLEGE;
        else if (amenity == "kindergarten" || amenity == "childcare" || building == "kindergarten" || Contains(n, "preschool") ||
            Contains(n, "montessori") || Contains(n, "day care") || Contains(n, "daycare") || Contains(n, "nursery") ||
            Contains(n, "child") || Contains(n, "early")) b.SchoolLevel = SCHOOL_PRESCHOOL;
        else if (Contains(n, "elementary") || Contains(n, "primary")) b.SchoolLevel = SCHOOL_ELEMENTARY;
        else if (Contains(n, "middle") || Contains(n, "intermediate")) b.SchoolLevel = SCHOOL_MIDDLE;
        else if (Contains(n, "high") || Contains(n, "secondary") || Contains(n, "upper school")) b.SchoolLevel = SCHOOL_HIGH;
        else b.SchoolLevel = SCHOOL_ANY;
        return;
    }

    static const char* kShopAmenities[] = { "restaurant", "fast_food", "bank", "fuel", "cafe", "pharmacy", "post_office", "pub",
        "cinema", "theatre", "ice_cream", "car_wash", "car_rental", "veterinary", "dentist", "doctors", "clinic", "bar", "marketplace" };
    for (const char* s : kShopAmenities) if (amenity == s) { b.type = COMMERCIAL; b.IsShop = true; return; }
    if (amenity == "police" || amenity == "fire_station" || amenity == "library" || amenity == "townhall" ||
        amenity == "community_centre" || amenity == "social_facility" || amenity == "place_of_worship") { b.type = GOVERNMENT; return; }

    if (building == "house" || building == "detached" || building == "terrace" || building == "semidetached_house" ||
        building == "townhome" || building == "townhouse" || building == "bungalow" || building == "static_caravan" ||
        building == "attached" || building == "farm") { b.type = SINGLE_FAMILY; return; }
    if (building == "apartments" || building == "residential" || building == "dormitory") { b.type = APARTMENT; return; }
    if (building == "retail" || building == "supermarket" || building == "kiosk" || building == "commercial") {
        b.type = COMMERCIAL; b.IsShop = (building != "commercial") || b.Area < 3000.0; return;
    }
    if (building == "office" || building == "hotel") { b.type = COMMERCIAL; return; }
    if (building == "industrial" || building == "warehouse" || building == "data_center" || building == "manufacture") { b.type = INDUSTRIAL; return; }
    if (building == "government" || building == "civic" || building == "public" || building == "hospital" ||
        building == "church" || building == "religious" || building == "fire_station") { b.type = GOVERNMENT; return; }
    if (building == "shed" || building == "garage" || building == "garages" || building == "roof" || building == "service" ||
        building == "parking" || building == "carport" || building == "storage_tank" || building == "construction" ||
        building == "greenhouse" || building == "canopy" || building == "stable" || building == "grandstand") { b.type = OUTBUILDING; return; }

    // "yes" / unknown: judge by size.
    b.type = (b.Area > 0.0 && b.Area < YARD_BUILDING_MAX_AREA) ? SINGLE_FAMILY : COMMERCIAL;
}

/*
std::vector<std::string> SimWorldLoader::ParseCSVLine(const std::string& line) {
    std::vector<std::string> res;
    std::string cell; bool q = false;
    for (char c : line) { if (c == '"')q = !q; else if (c == ',' && !q) { res.push_back(cell); cell.clear(); } else cell += c; } res.push_back(cell); return res;
}
*/

std::vector<std::string> SimWorldLoader::ParseCSVLine(const std::string& line) {
    std::vector<std::string> res;
    res.reserve(16); // Reserve common column count to avoid vector reallocs

    const char* start = line.c_str();
    const char* end = start + line.length();
    const char* current = start;
    const char* tokenStart = start;
    bool inQuote = false;
    bool hasQuotes = false;

    // Lambda to process and add a cell
    auto addCell = [&](const char* pEnd) {
        if (!hasQuotes) {
            // FAST PATH: No quotes, direct copy (memcpy)
            res.emplace_back(tokenStart, pEnd - tokenStart);
        }
        else {
            // SLOW PATH: Quotes exist, must strip them manually
            std::string cell;
            cell.reserve(pEnd - tokenStart); // Pre-allocate
            for (const char* p = tokenStart; p != pEnd; ++p) {
                if (*p != '"') cell += *p;
            }
            res.push_back(std::move(cell));
        }
        };

    while (current != end) {
        char c = *current;
        if (c == '"') {
            inQuote = !inQuote;
            hasQuotes = true;
        }
        else if (c == ',' && !inQuote) {
            // Delimiter found
            addCell(current);

            // Reset for next token
            tokenStart = current + 1;
            hasQuotes = false;
        }
        current++;
    }

    // Add the final token
    addCell(current);

    return res;
}


SimPoint SimWorldLoader::GeoToMeters(double lat, double lon, const SimParams& params) {
    double dy = (lat - params.CenterLat) * METERS_PER_DEG_LAT;
    double dx = (lon - params.CenterLon) * METERS_PER_DEG_LAT * std::cos(params.CenterLat * PI / 180.0);
    return { dx, dy };
}

/*
std::vector<SimPolygon> SimWorldLoader::ParseWKT_MultiPolygon(const std::string& wkt, const SimParams& params) {
    std::vector<SimPolygon> polys;
    std::string buf; bool inGroup = false;
    for (char c : wkt) {
        if (c == '(') { if (inGroup) buf.clear(); inGroup = true; }
        else if (c == ')') {
            if (inGroup && !buf.empty()) {
                SimPolygon poly;
                std::stringstream ss(buf); std::string pair;
                while (std::getline(ss, pair, ',')) {
                    std::stringstream ss2(pair); double x, y;
                    if (ss2 >> x >> y) poly.push_back(GeoToMeters(y, x, params));
                }
                if (poly.size() > 1) polys.push_back(poly);
                buf.clear();
            }
            inGroup = false;
        }
        else if (inGroup) buf += c;
    }
    return polys;
}
*/

std::vector<SimPolygon> SimWorldLoader::ParseWKT_MultiPolygon(const std::string& wkt, const SimParams& params) {
    std::vector<SimPolygon> polys;
    polys.reserve(32);

    const char* p = wkt.c_str();

    while (*p) {
        if (*p == '(') {
            p++; // Consume '('

            SimPolygon currentPoly;
            currentPoly.reserve(128);

            // Parse content until matching ')'
            while (*p && *p != ')') {

                // Reset on nested '(' (Handle MultiPolygon structure)
                if (*p == '(') {
                    if (!currentPoly.empty()) {
                        // If we had data, save it before clearing (unlikely in standard WKT but safe)
                        // Actually standard WKT clears context here.
                        polys.push_back(std::move(currentPoly));
                        currentPoly = SimPolygon();
                        currentPoly.reserve(128);
                    }
                    p++;
                    continue;
                }

                // Skip whitespace or commas
                if (std::isspace((unsigned char)*p) || *p == ',') {
                    p++;
                    continue;
                }

                // Attempt to parse X (Longitude)
                char* endPtr;
                double x = std::strtod(p, &endPtr);

                if (p == endPtr) {
                    // FIX: If we hit the closing paren, STOP. Do not skip it.
                    if (*p == ')') break;

                    // Otherwise it's garbage/text, skip it
                    p++;
                    continue;
                }
                p = endPtr;

                // Attempt to parse Y (Latitude)
                double y = std::strtod(p, &endPtr);

                if (p == endPtr) {
                    // Malformed pair?
                    if (*p == ')') break; // Safety check
                    continue;
                }
                p = endPtr;

                currentPoly.push_back(GeoToMeters(y, x, params));
            }

            if (currentPoly.size() > 1) {
                polys.push_back(std::move(currentPoly));
            }

            // Consume the closing ')'
            if (*p == ')') p++;
        }
        else {
            p++;
        }
    }
    return polys;
}

/*
void SimWorldLoader::PaintRoadLine(double x1, double y1, double x2, double y2, const SimParams& params, std::vector<GridNode>& grid) {
    if (grid.empty()) return;
    double gridSize = std::sqrt((double)grid.size());
    double cellSize = (params.RadiusMeters * 2.0) / gridSize;
    double dist = std::hypot(x2 - x1, y2 - y1);
    int steps = (int)(dist / (cellSize / 2.0));
    for (int i = 0; i <= steps; i++) {
        double t = (double)i / steps;
        double px = x1 + t * (x2 - x1); double py = y1 + t * (y2 - y1);
        int gx = (int)((px + params.RadiusMeters) / cellSize);
        int gy = (int)((py + params.RadiusMeters) / cellSize);
        int idx = gy * (int)gridSize + gx;
        if (idx >= 0 && idx < grid.size()) grid[idx].IsRoad = true;
    }
}
*/

void SimWorldLoader::PaintRoadLine(double x1, double y1, double x2, double y2, const SimParams& params, std::vector<GridNode>& grid, int gridSizeInt, double cellSize) {
    if (grid.empty()) return;

    double dist = std::hypot(x2 - x1, y2 - y1);

    // Optimization: Don't over-step. 1 step per 75% of cell size is sufficient for coverage.
    int steps = (int)(dist / (cellSize * 0.75));
    if (steps < 1) steps = 1;

    int lastIdx = -1; // Cache last index to avoid redundant writes

    for (int i = 0; i <= steps; i++) {
        double t = (double)i / steps;
        double px = x1 + t * (x2 - x1);
        double py = y1 + t * (y2 - y1);

        int gx = (int)((px + params.RadiusMeters) / cellSize);
        int gy = (int)((py + params.RadiusMeters) / cellSize);

        // Bounds check
        if (gx >= 0 && gx < gridSizeInt && gy >= 0 && gy < gridSizeInt) {
            int idx = gy * gridSizeInt + gx;

            // Optimization: Skip write if we are still in the same cell
            if (idx != lastIdx) {
                grid[idx].IsRoad = true;
                lastIdx = idx;
            }
        }
    }
}


// Priority decides which land cover wins where polygons overlap (e.g. a pond inside a park stays water).
static int TerrainPriority(TerrainType t) {
    switch (t) {
    case WATER: return 5;
    case WETLAND: case SAND: case ROCK: return 4;
    case FOREST: return 3;
    case GRASS: case T_CEMETERY: return 2;
    case T_RESIDENTIAL: case T_COMMERCIAL: case T_INDUSTRIAL: case T_PARKING: case URBAN: return 1;
    default: return 0;   // FIELD
    }
}

// Scanline fill of a polygon into the terrain grid (cell centres inside the polygon get the terrain).
// Previously an empty stub, so every cell stayed FIELD and forest/water rules never applied.
void SimWorldLoader::FillGridPolygon(const std::vector<SimPolygon>& rings, TerrainType type, double vegetationDensity, const SimParams& params, std::vector<GridNode>& grid) {
    if (grid.empty() || rings.empty() || rings[0].size() < 3) return;
    const SimPolygon& poly = rings[0];   // Outer ring bounds the scan; crossings from all rings give even-odd holes
    const int gridSize = (int)std::sqrt((double)grid.size());
    const double cellSize = (params.RadiusMeters * 2.0) / gridSize;
    const double R = params.RadiusMeters;
    const int priority = TerrainPriority(type);

    double minY = 1e300, maxY = -1e300;
    for (const auto& p : poly) { minY = (std::min)(minY, p.y); maxY = (std::max)(maxY, p.y); }
    int gy0 = (std::max)(0, (int)std::floor((minY + R) / cellSize));
    int gy1 = (std::min)(gridSize - 1, (int)std::floor((maxY + R) / cellSize));

    std::vector<double> xs;
    for (int gy = gy0; gy <= gy1; ++gy) {
        const double cy = gy * cellSize - R + cellSize * 0.5;
        xs.clear();
        for (const SimPolygon& ring : rings) {
            if (ring.size() < 3) continue;
            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
                const SimPoint& a = ring[i]; const SimPoint& b = ring[j];
                if ((a.y > cy) != (b.y > cy)) xs.push_back(a.x + (cy - a.y) * (b.x - a.x) / (b.y - a.y));
            }
        }
        std::sort(xs.begin(), xs.end());
        for (size_t k = 0; k + 1 < xs.size(); k += 2) {
            int gx0 = (std::max)(0, (int)std::ceil((xs[k] + R) / cellSize - 0.5));
            int gx1 = (std::min)(gridSize - 1, (int)std::floor((xs[k + 1] + R) / cellSize - 0.5));
            for (int gx = gx0; gx <= gx1; ++gx) {
                GridNode& n = grid[gy * gridSize + gx];
                if (TerrainPriority(n.Terrain) > priority) continue;
                n.Terrain = type;
                n.VegetationDensity = vegetationDensity;
                n.IsWater = (type == WATER);
            }
        }
    }
}

void SimWorldLoader::RasterizeBuilding(const SimPolygon& poly, BuildingType bType, const SimParams& params, int buildingIndex, std::vector<GridNode>& grid) {
    if (grid.empty() || poly.empty()) return;

    double gridSize = std::sqrt((double)grid.size());
    double cellSize = (params.RadiusMeters * 2.0) / gridSize;

    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    for (const auto& p : poly) {
        if (p.x < minX) minX = p.x; if (p.x > maxX) maxX = p.x;
        if (p.y < minY) minY = p.y; if (p.y > maxY) maxY = p.y;
    }

    int sx = (int)((minX + params.RadiusMeters) / cellSize);
    int ex = (int)((maxX + params.RadiusMeters) / cellSize);
    int sy = (int)((minY + params.RadiusMeters) / cellSize);
    int ey = (int)((maxY + params.RadiusMeters) / cellSize);

    if (sx < 0) sx = 0; if (ex >= gridSize) ex = (int)gridSize - 1;
    if (sy < 0) sy = 0; if (ey >= gridSize) ey = (int)gridSize - 1;

    for (int gy = sy; gy <= ey; gy++) {
        for (int gx = sx; gx <= ex; gx++) {
            // The cell's centre (it was the lower-left corner, which put buildings half a cell up and right).
            double cx = (gx + 0.5) * cellSize - params.RadiusMeters;
            double cy = (gy + 0.5) * cellSize - params.RadiusMeters;
            if (IsPointInPolygon({ cx, cy }, poly)) {
                int idx = gy * (int)gridSize + gx;
                if (idx >= 0 && idx < grid.size()) {
                    grid[idx].Building = bType;
                    grid[idx].BuildingRefID = buildingIndex;
                }
            }
        }
    }
}

bool SimWorldLoader::IsPointInPolygon(const SimPoint& p, const SimPolygon& poly) {
    bool inside = false;
    size_t j = poly.size() - 1;
    for (size_t i = 0; i < poly.size(); i++) {
        if ((poly[i].y > p.y) != (poly[j].y > p.y) &&
            (p.x < (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)) {
            inside = !inside;
        } j = i;
    }
    return inside;
}

// --- CSV feature source (the MFC app's export format) ---
void SimCsvFeatureSource::ForEach(SimLayer layer, const SimFeatureVisitor& visit) {
    const std::string& filename = layer == SimLayer::Roads ? m_Roads : layer == SimLayer::LandCover ? m_Env : m_Buildings;
    std::ifstream file(filename);
    if (!file.is_open()) return;
    std::string line; std::getline(file, line); // Skip header
    SimTags tags;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto row = SimWorldLoader::ParseCSVLine(line);
        tags.Clear();
        switch (layer) {
        case SimLayer::Roads:      // WKT, full_id, osm_id, osm_type, highway, ?, name, ...
            if (row.size() < 5) continue;
            tags.Set("highway", row[4]);
            if (row.size() > 6) tags.Set("name", row[6]);
            break;
        case SimLayer::LandCover:  // WKT, full_id, osm_id, osm_type, landuse, natural, ...
            if (row.size() < 6) continue;
            tags.Set("landuse", row[4]); tags.Set("natural", row[5]);
            break;
        case SimLayer::Buildings:  // WKT, full_id, osm_id, osm_type, waterway, building, name, amenity, ...
            if (row.size() < 8) continue;
            tags.Set("building", row[5]); tags.Set("name", row[6]); tags.Set("amenity", row[7]);
            break;
        }
        visit(row[0], tags);
    }
}

// --- Optional region-pack layers ---

int SimWorldLoader::PoiKindFor(const std::string& amenity, const std::string& shop, const std::string& healthcare) {
    if (shop == "supermarket" || shop == "grocery" || shop == "greengrocer" || shop == "wholesale" || shop == "butcher" || shop == "deli") return POI_GROCERY;
    if (shop == "convenience" || shop == "general" || shop == "variety_store" || shop == "department_store") return POI_CONVENIENCE;
    if (amenity == "pharmacy" || shop == "chemist" || healthcare == "pharmacy") return POI_PHARMACY;
    if (amenity == "hospital" || healthcare == "hospital") return POI_HOSPITAL;
    if (amenity == "police") return POI_POLICE;
    if (amenity == "fire_station") return POI_FIRE;
    if (shop == "weapons" || shop == "hunting" || shop == "guns") return POI_GUN_SHOP;
    if (amenity == "fuel") return POI_FUEL;
    return POI_NONE;
}

void SimWorldLoader::LoadCensusBlocks(SimFeatureSource& source, const SimParams& params, std::vector<SimCensusBlock>& blocks) {
    source.ForEach(SimLayer::CensusBlocks, [&](const std::string& wkt, const SimTags& tags) {
        SimCensusBlock b;
        b.GeoID = tags["geoid"];
        b.Population = std::atof(tags["pop100"].c_str());
        b.HousingUnits = std::atof(tags["hu100"].c_str());
        b.Jobs = std::atof(tags["jobs"].c_str());
        b.MinX = b.MinY = 1e300; b.MaxX = b.MaxY = -1e300;
        for (auto& rings : ParseWKT_PolygonsWithHoles(wkt, params)) {
            if (rings.empty() || rings[0].size() < 3) continue;
            for (const auto& p : rings[0]) {
                b.MinX = std::min(b.MinX, p.x); b.MaxX = std::max(b.MaxX, p.x);
                b.MinY = std::min(b.MinY, p.y); b.MaxY = std::max(b.MaxY, p.y);
            }
            b.Rings.push_back(std::move(rings[0]));
        }
        // Keep blocks that touch the world square.
        const double R = params.RadiusMeters;
        if (!b.Rings.empty() && b.MaxX >= -R && b.MinX <= R && b.MaxY >= -R && b.MinY <= R) blocks.push_back(std::move(b));
    });
}

void SimWorldLoader::LoadPois(SimFeatureSource& source, const SimParams& params, std::vector<SimPoi>& pois) {
    source.ForEach(SimLayer::Pois, [&](const std::string& wkt, const SimTags& tags) {
        const int kind = PoiKindFor(tags["amenity"], tags["shop"], tags["healthcare"]);
        if (kind == POI_NONE) return;
        // "POINT (lon lat)"
        const size_t open = wkt.find('(');
        if (open == std::string::npos) return;
        double lon = 0, lat = 0;
        if (std::sscanf(wkt.c_str() + open + 1, "%lf %lf", &lon, &lat) != 2) return;
        const SimPoint p = GeoToMeters(lat, lon, params);
        if (std::abs(p.x) > params.RadiusMeters || std::abs(p.y) > params.RadiusMeters) return;
        pois.push_back({ kind, p.x, p.y, tags["name"] });
    });
}
