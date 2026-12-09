#include "SimulationEngine.h"
#include <algorithm>
#include <cmath>

// --- SOLID WALLS (UseSolidWalls; docs/BEHAVIOR.md A.11) ---
// Bodies can't walk into a building's outline (the real polygon, as drawn), except:
//   - people into the building they are inside (InsideBuilding);
//   - out of any outline they are already standing in (nested OSM outlines, or anyone left inside a wall);
//   - into an outline that encloses where they are going (a complex drawn around the building they want);
//   - destroyed buildings, which are rubble.
// Getting in is done at the wall: someone walking up to the outline of the building they're heading for is at
// its door (PursueGoal, TryEnter), and EnterBuilding then puts them inside.
// Buildings not being entered push bodies away, more strongly the closer they are (zero at WALL_REPEL_METERS,
// growing as 1/distance), so movement bends round buildings before reaching them. A move the push didn't clear
// slides along the wall, turning away from the building's centre, and stops only in a corner.
//
// Index: for each 10 m grid cell, the buildings whose bounding box covers it (sorted (cell, building) pairs,
// with a byte per cell to skip the search where there are none).

namespace {
bool InsideOutline(double x, double y, const SimPolygon& poly) {   // Even-odd rule, as SimWorldLoader rasterises
    bool inside = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        if ((poly[i].y > y) != (poly[j].y > y) && x < (poly[j].x - poly[i].x) * (y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)
            inside = !inside;
    }
    return inside;
}
} // namespace

void SimulationEngine::BuildWallIndex() {
    m_WallCells.clear();
    m_WallFlag.assign(WorldGrid.size(), 0);
    if (m_GridSide <= 0) return;
    const double R = m_Params.RadiusMeters, inv = m_GridInvCell;
    for (int bi = 0; bi < (int)m_Buildings.size(); ++bi) {
        const SimBuilding& b = m_Buildings[bi];
        if (b.geometry.size() < 3) continue;
        double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
        for (const SimPoint& p : b.geometry) { x0 = std::min(x0, p.x); y0 = std::min(y0, p.y); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y); }
        const int gx0 = std::max(0, (int)((x0 + R) * inv)), gx1 = std::min(m_GridSide - 1, (int)((x1 + R) * inv));
        const int gy0 = std::max(0, (int)((y0 + R) * inv)), gy1 = std::min(m_GridSide - 1, (int)((y1 + R) * inv));
        for (int gy = gy0; gy <= gy1; ++gy)
            for (int gx = gx0; gx <= gx1; ++gx) {
                const int cell = gy * m_GridSide + gx;
                m_WallCells.push_back({ cell, bi });
                m_WallFlag[cell] = 1;
            }
    }
    std::sort(m_WallCells.begin(), m_WallCells.end());
}

int SimulationEngine::WallAt(double x, double y, int own, int except) const {
    const int skip[1] = { except };
    return WallAtSkip(x, y, own, skip, 1);
}

int SimulationEngine::WallAtSkip(double x, double y, int own, const int* skip, int nSkip) const {
    const int cell = GetGridIdx(x, y);
    if (cell < 0 || cell >= (int)m_WallFlag.size() || !m_WallFlag[cell]) return -1;
    // Inside their own building's outline: free, even where another outline overlaps it (OSM building parts).
    if (own >= 0 && own < (int)m_Buildings.size() && InsideOutline(x, y, m_Buildings[own].geometry)) return -1;
    auto it = std::lower_bound(m_WallCells.begin(), m_WallCells.end(), std::make_pair(cell, -1));
    for (; it != m_WallCells.end() && it->first == cell; ++it) {
        const int bi = it->second;
        if (bi == own || std::find(skip, skip + nSkip, bi) != skip + nSkip) continue;
        const SimBuilding& b = m_Buildings[bi];
        if (b.IsDestroyed) continue;
        if (InsideOutline(x, y, b.geometry)) return bi;
    }
    return -1;
}

int SimulationEngine::OutlinesAt(double x, double y, int* out, int maxOut) const {
    const int cell = GetGridIdx(x, y);
    if (cell < 0 || cell >= (int)m_WallFlag.size() || !m_WallFlag[cell]) return 0;
    int n = 0;
    auto it = std::lower_bound(m_WallCells.begin(), m_WallCells.end(), std::make_pair(cell, -1));
    for (; it != m_WallCells.end() && it->first == cell && n < maxOut; ++it)
        if (!m_Buildings[it->second].IsDestroyed && InsideOutline(x, y, m_Buildings[it->second].geometry)) out[n++] = it->second;
    return n;
}

bool SimulationEngine::InsideBuildingOutline(int bi, double x, double y) const {
    return bi >= 0 && bi < (int)m_Buildings.size() && m_Buildings[bi].geometry.size() >= 3 && InsideOutline(x, y, m_Buildings[bi].geometry);
}

// A spot for someone inside building bi: (x, y) if it is inside the outline, else the first point inside on the
// way to the door, else the door. (Spots chosen on the 10 m grid can fall just outside the real walls.)
void SimulationEngine::SnapIntoOutline(int bi, double& x, double& y) const {
    if (bi < 0 || bi >= (int)m_Buildings.size() || m_Buildings[bi].geometry.size() < 3 || InsideBuildingOutline(bi, x, y)) return;
    const SimBuilding& b = m_Buildings[bi];
    const double dx = b.DoorX - x, dy = b.DoorY - y, d = FastHypot(dx, dy);
    for (double s = 1.0; s < d; s += 1.0)
        if (InsideBuildingOutline(bi, x + dx / d * s, y + dy / d * s)) { x += dx / d * s; y += dy / d * s; return; }
    if (InsideBuildingOutline(bi, b.DoorX, b.DoorY)) { x = b.DoorX; y = b.DoorY; }
}

void MoveTrack::Note(double x, double y, double dx, double dy) {
    if (DirX == 0.0f && DirY == 0.0f) { DirX = (float)dx; DirY = (float)dy; return; }   // First leg
    if (dx * DirX + dy * DirY >= TRACK_TURN_COS) return;                                  // Still going the same way
    if (N > 0 && std::abs(X[N - 1] - x) + std::abs(Y[N - 1] - y) < TRACK_MIN_LEG_METERS) { DirX = (float)dx; DirY = (float)dy; return; }
    if (N == MAX) --N;   // Full: the latest turn replaces the last one kept
    X[N] = (float)x; Y[N] = (float)y; ++N;
    DirX = (float)dx; DirY = (float)dy;
}

template <class F> void SimulationEngine::ForEachWallNear(double x, double y, double r, F&& fn) const {
    if (m_GridSide <= 0 || m_WallFlag.empty()) return;
    const double R = m_Params.RadiusMeters, inv = m_GridInvCell;
    const int gx0 = std::max(0, (int)((x - r + R) * inv)), gx1 = std::min(m_GridSide - 1, (int)((x + r + R) * inv));
    const int gy0 = std::max(0, (int)((y - r + R) * inv)), gy1 = std::min(m_GridSide - 1, (int)((y + r + R) * inv));
    int seen[16]; int nSeen = 0;
    for (int gy = gy0; gy <= gy1; ++gy)
        for (int gx = gx0; gx <= gx1; ++gx) {
            const int c = gy * m_GridSide + gx;
            if (!m_WallFlag[c]) continue;
            auto it = std::lower_bound(m_WallCells.begin(), m_WallCells.end(), std::make_pair(c, -1));
            for (; it != m_WallCells.end() && it->first == c; ++it) {
                const int bi = it->second;
                if (std::find(seen, seen + nSeen, bi) != seen + nSeen) continue;
                if (nSeen < 16) seen[nSeen++] = bi;
                fn(bi);
            }
        }
}

namespace {
// Nearest point on a ring to (px, py): squared distance; edge = index i of the edge g[i-1] -> g[i] (g[n-1] -> g[0]
// for i = 0), t = position along it (0..1).
double NearestOnRing(const SimPolygon& g, double px, double py, double& qx, double& qy, int& edge, double& t) {
    double best = 1e300;
    for (size_t i = 0, j = g.size() - 1; i < g.size(); j = i++) {
        const double ex = g[i].x - g[j].x, ey = g[i].y - g[j].y, l2 = ex * ex + ey * ey;
        const double u = l2 > 1e-12 ? std::clamp(((px - g[j].x) * ex + (py - g[j].y) * ey) / l2, 0.0, 1.0) : 0.0;
        const double cx = g[j].x + ex * u, cy = g[j].y + ey * u, d2 = (px - cx) * (px - cx) + (py - cy) * (py - cy);
        if (d2 < best) { best = d2; qx = cx; qy = cy; edge = (int)i; t = u; }
    }
    return best;
}
} // namespace

bool SimulationEngine::WallLineClear(double x, double y, double ux, double uy, double len, int own, const int* skip, int nSkip) const {
    for (double s = 1.0; s < len; s += 1.0)
        if (WallAtSkip(x + ux * s, y + uy * s, own, skip, nSkip) >= 0) return false;
    return WallAtSkip(x + ux * len, y + uy * len, own, skip, nSkip) < 0;
}

double SimulationEngine::OutlinePerimeter(int bi) const {
    const SimPolygon& g = m_Buildings[bi].geometry;
    double p = 0.0;
    for (size_t i = 0, j = g.size() - 1; i < g.size(); j = i++) p += FastHypot(g[i].x - g[j].x, g[i].y - g[j].y);
    return p;
}

// Which way round building bi is shorter, for a body at (x, y) going to (tx, ty): along the outline from the
// point nearest the body to where the line from there to the target leaves the outline, both ways. +1: wall on
// the body's left (the tangent is the outward normal turned anticlockwise), -1: on its right.
signed char SimulationEngine::WallFollowSide(int bi, double x, double y, double tx, double ty) const {
    const SimPolygon& g = m_Buildings[bi].geometry;
    const size_t n = g.size();
    double qx = x, qy = y, t0 = 0.0; int e0 = 0;
    const double d = std::sqrt(NearestOnRing(g, x, y, qx, qy, e0, t0));
    double nx, ny;   // Outward normal at the body
    const double ux = tx - x, uy = ty - y, ul = FastHypot(ux, uy);
    if (d > 1e-6) { nx = (x - qx) / d; ny = (y - qy) / d; }
    else if (ul > 1e-6) { nx = -ux / ul; ny = -uy / ul; }
    else return 1;
    const double px = -ny, py = nx;   // Tangent for Side = +1
    // Fallback: the side the target lies towards.
    const signed char lean = (ux * px + uy * py) >= 0.0 ? 1 : -1;
    // Where the line from the wall point to the target last crosses the outline.
    double bestU = 1e-6; int e1 = -1; double t1 = 0.0;
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const double ex = g[i].x - g[j].x, ey = g[i].y - g[j].y;
        const double den = (tx - qx) * ey - (ty - qy) * ex;
        if (std::abs(den) < 1e-12) continue;
        const double wx = g[j].x - qx, wy = g[j].y - qy;
        const double u = (wx * ey - wy * ex) / den;              // Along wall point -> target
        const double v = (wx * (ty - qy) - wy * (tx - qx)) / den; // Along the edge
        if (u > bestU && u <= 1.0 && v >= 0.0 && v <= 1.0) { bestU = u; e1 = (int)i; t1 = v; }
    }
    if (e1 < 0) return lean;
    // Arc length of each point from vertex g[n-1], going forward (g[i-1] -> g[i]).
    auto edgeLen = [&](size_t i) { const size_t j = i ? i - 1 : n - 1; return FastHypot(g[i].x - g[j].x, g[i].y - g[j].y); };
    double total = 0.0, s0 = 0.0, s1 = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double l = edgeLen(i);
        if ((int)i == e0) s0 = total + t0 * l;
        if ((int)i == e1) s1 = total + t1 * l;
        total += l;
    }
    if (total < 1e-6) return lean;
    double fwd = s1 - s0; if (fwd < 0.0) fwd += total;
    const double back = total - fwd;
    if (std::abs(fwd - back) < 0.05 * total) return lean;   // About even: the way the target leans
    // Which Side walks forward along edge e0?
    const size_t j0 = e0 ? e0 - 1 : n - 1;
    const double fx = g[e0].x - g[j0].x, fy = g[e0].y - g[j0].y;
    const signed char forwardSide = (fx * px + fy * py) >= 0.0 ? 1 : -1;
    return fwd <= back ? forwardSide : (signed char)-forwardSide;
}

double SimulationEngine::MoveWalled(double& x, double& y, double dx, double dy, double len, int own, int* wall, MoveTrack* track,
                                    int enter, int pass, bool repel, WallFollow* follow, const SimPoint* target) const {
    if (wall) *wall = -1;
    if (len <= 0.0) return 0.0;
    if (!SolidWalls()) {
        if (follow) follow->Stop();
        if (track) track->Note(x, y, dx, dy);
        x += dx * len; y += dy * len;
        return len;
    }
    // Outlines that don't stop this move: any it starts in (free to walk out), and one enclosing the destination.
    int skip[6]; int nSkip = OutlinesAt(x, y, skip, 4);
    if (pass >= 0) skip[nSkip++] = pass;
    const int nWallSkip = nSkip;            // These, and own, never stop the move...
    if (enter >= 0) skip[nSkip++] = enter;  // ...the building being entered stops it (its wall is the door) but doesn't push
    const double R = WALL_REPEL_METERS, invR = 1.0 / R;

    // Wall following: where the move is going (the target, or a point well ahead), and whether an episode under
    // way still applies (same place, same aim, the building still standing).
    // (Not indoors: inside a building they move about within its walls.)
    WallFollow* wf = m_Params.UseWallFollowing && own < 0 ? follow : nullptr;
    if (follow && !wf) follow->Stop();
    double tx = 0.0, ty = 0.0;
    if (wf) {
        if (target) { tx = target->x; ty = target->y; }
        else { tx = x + dx * WALL_FOLLOW_VIRTUAL_TARGET; ty = y + dy * WALL_FOLLOW_VIRTUAL_TARGET; }
        if (wf->Building >= 0) {
            bool keep = FastHypot(x - wf->LastX, y - wf->LastY) < 3.0 && wf->Building != enter && !m_Buildings[wf->Building].IsDestroyed;
            if (keep && target) {
                keep = FastHypot(tx - wf->TargetX, ty - wf->TargetY) <= std::max(10.0, 0.3 * FastHypot(tx - x, ty - y));
            } else if (keep) {
                const double ax = wf->TargetX - x, ay = wf->TargetY - y, al = FastHypot(ax, ay);
                keep = al > 1e-6 && (ax * dx + ay * dy) / al >= WALL_FOLLOW_TURN_COS;
                if (keep) { tx = wf->TargetX; ty = wf->TargetY; }
            }
            if (!keep) wf->Stop();
        }
    }
    auto startFollow = [&](int bi) {
        wf->Building = bi; wf->Flipped = false; wf->Walked = 0.0f;
        wf->Side = WallFollowSide(bi, x, y, tx, ty);
        wf->HitDist = (float)FastHypot(tx - x, ty - y);
        wf->TargetX = (float)tx; wf->TargetY = (float)ty;
        wf->Limit = (float)(OutlinePerimeter(bi) * WALL_FOLLOW_LIMIT_FACTOR + WALL_FOLLOW_LIMIT_EXTRA);
    };

    // Push away from the walls of buildings within R that aren't being entered: zero at R, growing as 1/distance.
    // With wall following every building near the point counts; without, those found in the cells at the point and
    // R ahead (as before).
    auto push = [&](double px, double py, double ux, double uy, double& fx, double& fy, int& nearest) {
        fx = fy = 0.0; nearest = -1;
        double nearestD = 1e300;
        auto visit = [&](int bi) {
            if (bi == own || std::find(skip, skip + nSkip, bi) != skip + nSkip) return;
            const SimBuilding& b = m_Buildings[bi];
            if (b.IsDestroyed) return;
            double qx = 0, qy = 0, t; int e;
            const double d = std::sqrt(NearestOnRing(b.geometry, px, py, qx, qy, e, t));
            if (d >= R || d < 1e-6) return;
            const double w = WALL_REPEL_STRENGTH * (1.0 / std::max(d, WALL_REPEL_MIN_METERS) - invR);
            fx += (px - qx) / d * w; fy += (py - qy) / d * w;
            if (d < nearestD) { nearestD = d; nearest = bi; }
        };
        if (wf) { ForEachWallNear(px, py, R, visit); return; }
        int seen[8]; int nSeen = 0;
        const int cells[2] = { GetGridIdx(px, py), GetGridIdx(px + ux * R, py + uy * R) };
        for (int c : cells) {
            if (c < 0 || c >= (int)m_WallFlag.size() || !m_WallFlag[c]) continue;
            auto it = std::lower_bound(m_WallCells.begin(), m_WallCells.end(), std::make_pair(c, -1));
            for (; it != m_WallCells.end() && it->first == c; ++it) {
                const int bi = it->second;
                if (std::find(seen, seen + nSeen, bi) != seen + nSeen) continue;
                if (nSeen < 8) seen[nSeen++] = bi;
                visit(bi);
            }
        }
    };

    double moved = 0.0;
    bool justLeft = false;   // Stopped following here: go straight along the clear line, no push, for one probe
    int idle = 0;            // Loop turns without moving (a guard against switching modes on the spot)
    while (moved < len - 1e-9 && idle < 8) {
        // --- Following a wall: along it, keeping WALL_FOLLOW_CLEARANCE, until the way to the target is clear ---
        if (wf && wf->Building >= 0) {
            const double ex = tx - x, ey = ty - y, el = FastHypot(ex, ey);
            if (el < 1e-6) { wf->Stop(); break; }
            const double look = std::min(el, WALL_FOLLOW_LOOKAHEAD);
            if ((el <= WALL_FOLLOW_LOOKAHEAD || el < wf->HitDist - WALL_FOLLOW_PROGRESS) && WallLineClear(x, y, ex / el, ey / el, look, own, skip, nSkip)) {
                wf->Stop(); justLeft = true; ++idle;   // Round it: carry on
                continue;
            }
            // One building at a time (with the union of several, the nearest wall can flip from one side of a gap
            // to the other, and the way along it with it); another building in the way takes over, same hand on the wall.
            const SimBuilding& fb = m_Buildings[wf->Building];
            double qx = 0, qy = 0, qt; int qe;
            const double d = fb.IsDestroyed ? 1e300 : std::sqrt(NearestOnRing(fb.geometry, x, y, qx, qy, qe, qt));
            if (d > WALL_FOLLOW_SEARCH) { wf->Stop(); justLeft = true; ++idle; continue; }   // The wall fell away (pushed off, or gone)
            double nx, ny;   // Outward normal
            if (d > 1e-6) { nx = (x - qx) / d; ny = (y - qy) / d; } else { nx = -ex / el; ny = -ey / el; }
            const double side = wf->Side;
            const double corr = std::clamp((WALL_FOLLOW_CLEARANCE - d) / WALL_FOLLOW_CLEARANCE, -1.0, 1.0);
            double mx = -ny * side + corr * nx, my = nx * side + corr * ny;
            const double ml = FastHypot(mx, my);
            if (ml < 1e-9) { mx = -ny * side; my = nx * side; } else { mx /= ml; my /= ml; }
            const double s = std::min(WALL_FOLLOW_STEP, len - moved);
            // Blocked (an inside corner, or another building): turn away from the wall, a little more each try.
            int hit = -1, other = -1; bool went = false;
            for (int k = 0; k <= 4 && !went; ++k) {
                double rx = mx, ry = my;
                if (k) {
                    const double a = -side * k * (PI / 6.0), c = std::cos(a), sn = std::sin(a);
                    rx = mx * c - my * sn; ry = mx * sn + my * c;
                }
                const double px = x + rx * s, py = y + ry * s;
                const int b = WallAtSkip(px, py, own, skip, nWallSkip);
                if (b < 0) {
                    if (track) track->Note(x, y, rx, ry);
                    x = px; y = py; moved += s; wf->Walked += (float)s; went = true;
                }
                else {
                    hit = b;
                    if (b == enter) break;
                    if (b != wf->Building) { other = b; break; }   // Another building in the way: follow that one
                }
            }
            if (!went && other >= 0) {
                wf->Building = other;
                wf->Limit = (float)std::min(WALL_FOLLOW_LIMIT_MAX, wf->Limit + OutlinePerimeter(other));
                ++idle; continue;
            }
            if (!went) {
                if (hit >= 0 && hit == enter) { if (wall) *wall = enter; wf->Stop(); break; }   // At the door
                if (!wf->Flipped) { wf->Side = (signed char)-wf->Side; wf->Flipped = true; ++idle; continue; }   // Dead end: back the other way
                if (wall) *wall = hit >= 0 ? hit : wf->Building;
                wf->Stop(); break;   // Boxed in
            }
            idle = 0;
            if (wf->Walked > wf->Limit) { if (wall) *wall = wf->Building; wf->Stop(); break; }   // Not getting round: give up
            continue;
        }

        // --- Walking: straight on, bent by the walls' push ---
        double ux = dx, uy = dy;
        double s = std::min(WALL_PROBE_METERS, len - moved);
        if (wf) {   // Aim at the target (a follow round a building may have moved the body off the line)
            const double ex = tx - x, ey = ty - y, el = FastHypot(ex, ey);
            if (el < 1e-6) break;
            ux = ex / el; uy = ey / el;
            if (target) s = std::min(s, el);
        }
        // Deflect: the wanted direction plus the walls' push; when the push turns it back, go along the wall (or,
        // following walls, start walking round the building).
        double mx = ux, my = uy;
        if (repel && !justLeft) {
            double fx, fy; int nb;
            push(x, y, ux, uy, fx, fy, nb);
            if (nb >= 0) {
                double vx = ux + fx, vy = uy + fy;
                if (vx * ux + vy * uy < 0.1) {
                    if (wf) { startFollow(nb); ++idle; continue; }
                    const double fl = FastHypot(fx, fy), nx = fx / fl, ny = fy / fl;
                    vx = ux - (ux * nx + uy * ny) * nx; vy = uy - (ux * nx + uy * ny) * ny;   // Along the wall
                    if (FastHypot(vx, vy) < 0.2) {   // Head-on: go round the side away from the building's centre
                        const SimBuilding& sb = m_Buildings[nb];
                        const double side = (sb.CenterX - x) * uy - (sb.CenterY - y) * ux;
                        vx = side > 0.0 ? -uy : uy; vy = side > 0.0 ? ux : -ux;
                    }
                }
                const double vl = FastHypot(vx, vy);
                if (vl > 1e-9) { mx = vx / vl; my = vy / vl; }
            }
        }
        double nx = x + mx * s, ny = y + my * s;
        int b = WallAtSkip(nx, ny, own, skip, nWallSkip);
        if (b < 0) {
            if (track) track->Note(x, y, mx, my);
            x = nx; y = ny; moved += s; justLeft = false; idle = 0;
            continue;
        }
        if (b == enter) { if (wall) *wall = b; break; }   // At the door
        if (wf) { startFollow(b); justLeft = false; ++idle; continue; }   // In the way: walk round it
        if (wall) *wall = b;
        // Still blocked (a corner the push didn't clear): turn away from the building's centre, a little more each
        // try, up to a right angle.
        const SimBuilding& sb = m_Buildings[b];
        const double side = (sb.CenterX - x) * my - (sb.CenterY - y) * mx;   // > 0: centre to the right of travel
        const double sign = side > 0.0 ? 1.0 : -1.0;                        // Turn left (+) when the centre is right
        bool slid = false;
        for (int k = 1; k <= 3 && !slid; ++k) {
            for (int flip = 0; flip < 2 && !slid; ++flip) {
                const double a = (flip ? -sign : sign) * k * (PI / 6.0);
                const double c = std::cos(a), sn = std::sin(a);
                const double rx = mx * c - my * sn, ry = mx * sn + my * c;
                nx = x + rx * s; ny = y + ry * s;
                if (WallAtSkip(nx, ny, own, skip, nWallSkip) >= 0) continue;
                if (track) track->Note(x, y, rx, ry);
                x = nx; y = ny; moved += s; slid = true;
            }
        }
        if (!slid) break;   // A corner: stop here this tick
    }
    if (wf && wf->Building >= 0) { wf->LastX = (float)x; wf->LastY = (float)y; }
    return moved;
}

// Bodies standing inside an outline they don't belong in (zsim in_walls_h / in_walls_z; should stay near zero).
void SimulationEngine::CountWallIntrusions() {
    long h = 0, z = 0;
    if (!m_WallCells.empty()) {
        for (const Human& p : Humans) if (p.IsActive && WallAt(p.X, p.Y, p.InsideBuilding, -1) >= 0) ++h;
        for (const Zombie& q : Zombies) if (q.IsActive && WallAt(q.X, q.Y, -1, -1) >= 0) ++z;
    }
    m_Stats.HumansInWalls = h; m_Stats.ZombiesInWalls = z;
    // Stopped by a wall: on the move outdoors, a wall stopped them (not the door they want) and they got less than
    // 1 m this tick. And how many are walking round a building now.
    long hs = 0, zs = 0, hf = 0, zf = 0;
    for (const Human& p : Humans) {
        if (!p.IsActive) continue;
        if (p.Follow.Building >= 0) ++hf;
        if (p.WallBuilding < 0 || FastHypot(p.X - p.PrevX, p.Y - p.PrevY) >= 1.0 || IsInside(p)) continue;
        if (p.State != STATE_FLEEING && p.State != STATE_ROAMING && p.State != STATE_COMMUTING && p.State != STATE_RETURNING &&
            p.State != STATE_SCAVENGING) continue;
        const int wb = p.WallBuilding;
        if (wb == p.HomeBuildingID || wb == p.ShelterBuildingID || wb == p.ShelterTarget || WallAt(p.GoalX, p.GoalY, -1, -1) == wb) continue;
        ++hs;
    }
    for (const Zombie& q : Zombies) {
        if (!q.IsActive) continue;
        if (q.Follow.Building >= 0) ++zf;
        if (q.WallBuilding < 0 || q.State == Z_WAITING || q.State == Z_DORMANT || q.WallBuilding == q.SiegeBuilding) continue;
        if (FastHypot(q.X - q.PrevX, q.Y - q.PrevY) < 1.0) ++zs;
    }
    m_Stats.WallStuckHumans = hs; m_Stats.WallStuckZombies = zs;
    m_Stats.WallFollowingHumans = hf; m_Stats.WallFollowingZombies = zf;
}

// People in each building (inside its walls), for the building panel: CurrentOccupants, and how many of them live
// there (residents of a home or members of the family/group that holds it).
void SimulationEngine::CountOccupants() {
    for (SimBuilding& b : m_Buildings) { b.CurrentOccupants = 0; b.ResidentOccupants = 0; }
    for (const Human& h : Humans) {
        if (!h.IsActive) continue;
        int b = -1;
        if (m_Params.UseBuildingAccess) { if (IsInside(h)) b = h.InsideBuilding; }
        else b = IntactBuildingAt(h.X, h.Y);
        if (b < 0 || b >= (int)m_Buildings.size()) continue;
        m_Buildings[b].CurrentOccupants++;
        if (b == h.HomeBuildingID || b == h.ShelterBuildingID) m_Buildings[b].ResidentOccupants++;
    }
}
