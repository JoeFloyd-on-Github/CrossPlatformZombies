#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>

// --- SIGHT MASK AND LIGHT ---
// Terrain and buildings never change, so how far one can see from a cell in a given direction can be worked
// out once: march outward keeping the steepest ground slope seen so far (a horizon sweep, as in solar-shading
// GIS tools); a target further on is visible while the slope to its eyes is at least that steep, and a wall ends
// the view. Each cell stores, per compass sector, that clear distance and the mean forest penalty up to it, so a
// sight check becomes one lookup instead of a walk of up to 50 cells. Built lazily per 1 km chunk.
//
// Approximations against the exact trace (SightDistanceExact): the shortest of three rays per 22.5 deg sector
// (narrow gaps between buildings are missed), the first blocked distance ends the view (a far hillside facing
// the viewer is not seen), destroyed buildings still block (rubble), and forest is a mean penalty per metre.

namespace {
const double kPi = 3.14159265358979323846;
const int kClearBits = 10, kClearMax = (1 << kClearBits) - 1;   // Clear distance in metres (<= 1023)
const double kForestScale = 16.0;                                // Forest penalty per metre, 6 bits / 16

long long DaysFromCivil(int y, int m, int d) {   // Days since 1970-01-01 (proleptic Gregorian)
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}
}

void SimulationEngine::InitSightMask() {
    m_SightChunks.reset();
    m_SightChunkCount = 0;
    if (!m_Params.UseSightMask || m_CostGridSize <= 0 || WorldGrid.empty()) return;
    const SimConfig& c = m_Params.Config;
    m_SightMaskRange = std::min((double)kClearMax, std::max({ c.ZombieDetect_Open, c.HumanDetect_Open_Day, c.HumanDetect_Open_Night, SIGHT_RANGE_DAY_METERS }));
    m_SightChunkCount = (m_CostGridSize + SIGHT_MASK_CHUNK_CELLS - 1) / SIGHT_MASK_CHUNK_CELLS;
    m_SightChunks.reset(new SightChunk[(size_t)m_SightChunkCount * m_SightChunkCount]);
}

size_t SimulationEngine::SightMaskBytes() const {
    size_t n = 0;
    const int total = m_SightChunkCount * m_SightChunkCount;
    for (int i = 0; i < total; ++i)
        if (m_SightChunks[i].Data) n += (size_t)SIGHT_MASK_CHUNK_CELLS * SIGHT_MASK_CHUNK_CELLS * SIGHT_MASK_DIRS * sizeof(uint16_t);
    return n;
}

void SimulationEngine::BuildSightChunk(int chunk) const {
    const int gs = m_CostGridSize, N = SIGHT_MASK_CHUNK_CELLS;
    const int cx0 = (chunk % m_SightChunkCount) * N, cy0 = (chunk / m_SightChunkCount) * N;
    std::unique_ptr<uint16_t[]> data(new uint16_t[(size_t)N * N * SIGHT_MASK_DIRS]);
    const double cell = m_CostGridCell, step = SIGHT_SAMPLE_METERS, maxR = m_SightMaskRange;
    const bool terrain = m_HasElevation && m_Params.UseElevation;
    const int nSteps = (int)(maxR / step);
    double rayDx[SIGHT_MASK_DIRS][SIGHT_MASK_RAYS], rayDy[SIGHT_MASK_DIRS][SIGHT_MASK_RAYS];
    const double sector = 2.0 * kPi / SIGHT_MASK_DIRS;
    for (int d = 0; d < SIGHT_MASK_DIRS; ++d)
        for (int r = 0; r < SIGHT_MASK_RAYS; ++r) {
            const double off = SIGHT_MASK_RAYS == 1 ? 0.0 : (r - (SIGHT_MASK_RAYS - 1) * 0.5) * sector / SIGHT_MASK_RAYS;
            rayDx[d][r] = std::cos(d * sector + off); rayDy[d][r] = std::sin(d * sector + off);
        }

    for (int ly = 0; ly < N; ++ly)
        for (int lx = 0; lx < N; ++lx) {
            uint16_t* out = &data[((size_t)ly * N + lx) * SIGHT_MASK_DIRS];
            const int cx = cx0 + lx, cy = cy0 + ly;
            if (cx >= gs || cy >= gs) { for (int d = 0; d < SIGHT_MASK_DIRS; ++d) out[d] = 0; continue; }
            const int ia = cy * gs + cx;
            const GridNode& o = WorldGrid[ia];
            const int ownBuilding = o.BuildingRefID;
            const double za = terrain ? o.Elevation + SIGHT_EYE_HEIGHT_METERS : 0.0;
            const double ox = (cx + 0.5) * cell, oy = (cy + 0.5) * cell;   // Grid coordinates (origin at the corner)
            for (int d = 0; d < SIGHT_MASK_DIRS; ++d) {
                double clearMin = maxR, forestSum = 0.0;
                for (int r = 0; r < SIGHT_MASK_RAYS; ++r) {
                    double clear = maxR, extra = 0.0, maxSlope = -1e300;
                    int last = ia;
                    for (int k = 1; k <= nSteps; ++k) {
                        const double s = k * step;
                        const int gx = (int)((ox + rayDx[d][r] * s) / cell), gy = (int)((oy + rayDy[d][r] * s) / cell);
                        if (gx < 0 || gy < 0 || gx >= gs || gy >= gs) break;   // Nobody stands off the map
                        const int gi = gy * gs + gx;
                        if (gi == last) continue;
                        last = gi;
                        const GridNode& c = WorldGrid[gi];
                        // A target standing here: hidden if the ground nearer the viewer rises above the eye line.
                        if (terrain && (c.Elevation + SIGHT_EYE_HEIGHT_METERS - za) / s < maxSlope) { clear = s - step * 0.5; break; }
                        // Walls end the view (a target right in front of them is still seen).
                        if (c.BuildingRefID >= 0 && c.BuildingRefID != ownBuilding) { clear = s - step * 0.5; break; }
                        if (terrain) maxSlope = std::max(maxSlope, (c.Elevation - za) / s);
                        if (c.Terrain == FOREST) extra += step * (SIGHT_FOREST_COST - 1.0) * std::min(1.0, c.VegetationDensity / 0.9);
                    }
                    clearMin = std::min(clearMin, clear);
                    forestSum += clear > 0 ? extra / clear : 0.0;
                }
                const int cq = (int)std::lround(std::clamp(clearMin, 0.0, (double)kClearMax));
                const int fq = (int)std::lround(std::clamp(forestSum / SIGHT_MASK_RAYS * kForestScale, 0.0, 63.0));
                out[d] = (uint16_t)(cq | (fq << kClearBits));
            }
        }
    m_SightChunks[chunk].Data = std::move(data);
}

double SimulationEngine::SightDistanceMask(double ax, double ay, double bx, double by) const {
    const double dx = bx - ax, dy = by - ay, len = FastHypot(dx, dy);
    if (len < SIGHT_SAMPLE_METERS) return len;
    if (len > m_SightMaskRange) return SightDistanceExact(ax, ay, bx, by, -1, -1);
    const int gs = m_CostGridSize, N = SIGHT_MASK_CHUNK_CELLS;
    const double R = m_Params.RadiusMeters, inv = 1.0 / m_CostGridCell;
    const int cx = (int)((ax + R) * inv), cy = (int)((ay + R) * inv);
    if (cx < 0 || cy < 0 || cx >= gs || cy >= gs) return SightDistanceExact(ax, ay, bx, by, -1, -1);
    const int chunk = (cy / N) * m_SightChunkCount + cx / N;
    SightChunk& ch = m_SightChunks[chunk];
    std::call_once(ch.Once, [&] { BuildSightChunk(chunk); });
    double a = std::atan2(dy, dx);
    if (a < 0) a += 2.0 * kPi;
    const int sector = (int)std::lround(a / (2.0 * kPi / SIGHT_MASK_DIRS)) % SIGHT_MASK_DIRS;
    const uint16_t e = ch.Data[((size_t)(cy % N) * N + (cx % N)) * SIGHT_MASK_DIRS + sector];
    const double clear = e & kClearMax;
    if (len > clear) return -1.0;
    return len * (1.0 + (e >> kClearBits) / kForestScale);
}

// Sun and moon from the sim date and clock. Accurate to a few degrees, which is plenty for light levels.
void SimulationEngine::UpdateAmbientLight() {
    const WeatherState& w = m_Weather.Current();
    const double lat = m_Params.CenterLat * kPi / 180.0, lon = m_Params.CenterLon;
    // Local clock is taken as standard time of the nearest 15 deg meridian; solar time corrects for longitude.
    const double solarHour = m_Params.CurrentTimeOfDay + (lon - 15.0 * std::round(lon / 15.0)) / 15.0;
    const double decl = 23.44 * kPi / 180.0 * std::sin(2.0 * kPi * (284 + w.DayOfYear) / 365.0);
    const double hourAngle = (solarHour - 12.0) * 15.0 * kPi / 180.0;
    const double sunSin = std::sin(lat) * std::sin(decl) + std::cos(lat) * std::cos(decl) * std::cos(hourAngle);
    m_SunAltitudeDeg = std::asin(std::clamp(sunSin, -1.0, 1.0)) * 180.0 / kPi;
    // Azimuth (degrees clockwise from north), for drawing: the direction of the light and its shadows.
    auto azimuth = [&](double ha, double dec) {
        double a = std::atan2(-std::sin(ha) * std::cos(dec), std::cos(lat) * std::sin(dec) - std::sin(lat) * std::cos(dec) * std::cos(ha)) * 180.0 / kPi;
        return a < 0 ? a + 360.0 : a;
    };
    m_SunAzimuthDeg = azimuth(hourAngle, decl);

    // Moon: phase from the days since a known new moon (2000-01-06 18:14 UTC); it trails the sun by the phase.
    const double synodic = 29.530588;
    const double days = (double)(DaysFromCivil(w.Year, w.Month, w.Day) - DaysFromCivil(2000, 1, 6)) + m_Params.CurrentTimeOfDay / 24.0 - 18.23 / 24.0;
    double age = std::fmod(days, synodic); if (age < 0) age += synodic;
    const double illum = 0.5 * (1.0 - std::cos(2.0 * kPi * age / synodic));
    const double moonHA = hourAngle - 2.0 * kPi * age / synodic;
    const double moonSin = std::cos(lat) * std::cos(moonHA);   // Declination taken as 0
    m_MoonLight = moonSin > 0 ? illum * std::sqrt(moonSin) : 0.0;
    m_MoonAltitudeDeg = std::asin(std::clamp(moonSin, -1.0, 1.0)) * 180.0 / kPi;
    m_MoonAzimuthDeg = azimuth(moonHA, 0.0);

    double night = LIGHT_STARLIGHT_SIGHT_METERS + (LIGHT_FULL_MOON_SIGHT_METERS - LIGHT_STARLIGHT_SIGHT_METERS) * m_MoonLight;
    if (w.Raining) night = std::max(LIGHT_STARLIGHT_SIGHT_METERS * LIGHT_RAIN_FACTOR, night * LIGHT_RAIN_FACTOR);
    if (m_SunAltitudeDeg >= 0.0) m_AmbientSightMeters = LIGHT_DAY_SIGHT_METERS;
    else if (m_SunAltitudeDeg <= LIGHT_TWILIGHT_SUN_DEG) m_AmbientSightMeters = night;
    else {
        const double t = m_SunAltitudeDeg / LIGHT_TWILIGHT_SUN_DEG;   // 0 at sunset, 1 at -6 deg
        m_AmbientSightMeters = LIGHT_SUNSET_SIGHT_METERS * std::pow(night / LIGHT_SUNSET_SIGHT_METERS, t);
    }
    const double elapsedDays = m_Params.TotalSimDays + (m_Params.CurrentTimeOfDay - m_StartHour) / 24.0;
    m_PowerUp = elapsedDays < POWER_FAIL_DAYS;
}

double SimulationEngine::LightRange(double x, double y) const {
    if (!m_Params.UseLight) return 1e9;
    double r = m_AmbientSightMeters;
    if (r < LIGHT_STREET_SIGHT_METERS && m_PowerLayout) {
        const int f = m_PowerLayout->FeederAt(x, y);   // Street lights work where the feeder is live
        const int gi = (f >= 0 && f < (int)m_FeederPowered.size() && m_FeederPowered[f]) ? GetGridIdx(x, y) : -1;
        if (gi >= 0) {
            const GridNode& c = WorldGrid[gi];
            if (c.IsRoad) r = std::max(r, LIGHT_STREET_SIGHT_METERS);
            else if (c.Terrain == T_COMMERCIAL || c.Terrain == T_INDUSTRIAL || c.Terrain == T_PARKING) r = std::max(r, LIGHT_COMMERCIAL_SIGHT_METERS);
        }
    }
    return r;
}
