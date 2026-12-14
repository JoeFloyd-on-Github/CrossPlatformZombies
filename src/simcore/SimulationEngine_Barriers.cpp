#include "SimulationEngine.h"

#include <algorithm>
#include <cmath>

// --- PLAYER-BUILT BARRIERS: fences, walls, sandbags drawn on the map ---
// A barrier is a polyline split into panels of at most BARRIER_PANEL_METERS. Zombies can't cross an intact panel:
// their move stops short of it (sliding along it, so they can find a way round an open fence). A zombie that has
// someone or something to reach and is stopped pushes at the panel and wears it down
// (BARRIER_DAMAGE_PER_ZOMBIE_PER_HOUR); a panel at 0 HP is breached and lets them through. People climb over
// or use the gates. Tall solid barriers (board fence, palisade, sheet wall) block sight both ways.

namespace {
const double kCell = 10.0;
long long BCell(int cx, int cy) { return ((long long)(cx & 0x1FFFFF) << 21) | (long long)(cy & 0x1FFFFF); }

// Do segments p1-p2 and q1-q2 cross? t: where along p1-p2.
bool SegCross(double p1x, double p1y, double p2x, double p2y, double q1x, double q1y, double q2x, double q2y, double& t) {
    const double rx = p2x - p1x, ry = p2y - p1y, sx = q2x - q1x, sy = q2y - q1y;
    const double den = rx * sy - ry * sx;
    if (std::abs(den) < 1e-12) return false;
    const double qpx = q1x - p1x, qpy = q1y - p1y;
    t = (qpx * sy - qpy * sx) / den;
    const double u = (qpx * ry - qpy * rx) / den;
    return t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0;
}
}

const char* SimulationEngine::BarrierTypeName(int type) {
    static const char* names[] = { "Sandbags", "Chain-link fence", "Board fence", "Palisade", "Sheet wall with razor wire", "Concrete barriers" };
    return type >= 0 && type < BARRIER_TYPE_COUNT ? names[type] : "Barrier";
}

int SimulationEngine::AddBarrier(const std::vector<SimPoint>& points, int type, bool closed) {
    if (points.size() < 2) return -1;
    PriorityLock lock(*this);
    SimBarrier b;
    b.ID = m_NextBarrierID++;
    b.Type = (unsigned char)std::clamp(type, 0, (int)BARRIER_TYPE_COUNT - 1);
    b.Closed = closed && points.size() >= 3;
    // Split into panels.
    const size_t n = points.size();
    for (size_t i = 0; i < n; ++i) {
        const SimPoint a = points[i];
        if (!b.Closed && i + 1 == n) { b.Points.push_back(a); break; }
        const SimPoint c = points[(i + 1) % n];
        const double len = FastHypot(c.x - a.x, c.y - a.y);
        const int parts = (std::max)(1, (int)std::ceil(len / BARRIER_PANEL_METERS));
        for (int k = 0; k < parts; ++k) b.Points.push_back({ a.x + (c.x - a.x) * k / parts, a.y + (c.y - a.y) * k / parts });
    }
    const size_t edges = b.Closed ? b.Points.size() : b.Points.size() - 1;
    if (edges < 1) return -1;
    b.MaxHealth = (float)BARRIER_PANEL_HP[b.Type];
    b.EdgeHealth.assign(edges, b.MaxHealth);
    m_Barriers.push_back(std::move(b));
    RebuildBarrierIndex();
    m_BarriersChanged = true;
    PublishSnapshot();
    return m_Barriers.back().ID;
}

bool SimulationEngine::RemoveBarrier(int id) {
    PriorityLock lock(*this);
    auto it = std::find_if(m_Barriers.begin(), m_Barriers.end(), [&](const SimBarrier& b) { return b.ID == id; });
    if (it == m_Barriers.end()) return false;
    m_Barriers.erase(it);
    RebuildBarrierIndex();
    m_BarriersChanged = true;
    PublishSnapshot();
    return true;
}

bool SimulationEngine::RepairBarrier(int id) {
    PriorityLock lock(*this);
    for (SimBarrier& b : m_Barriers)
        if (b.ID == id) { std::fill(b.EdgeHealth.begin(), b.EdgeHealth.end(), b.MaxHealth); m_BarriersChanged = true; PublishSnapshot(); return true; }
    return false;
}

void SimulationEngine::RebuildBarrierIndex() {
    m_BarrierCells.clear();
    m_BarrierBox[0] = m_BarrierBox[1] = 1e300; m_BarrierBox[2] = m_BarrierBox[3] = -1e300;
    for (const SimBarrier& b : m_Barriers)
        for (const SimPoint& p : b.Points) {
            m_BarrierBox[0] = (std::min)(m_BarrierBox[0], p.x - 1); m_BarrierBox[1] = (std::min)(m_BarrierBox[1], p.y - 1);
            m_BarrierBox[2] = (std::max)(m_BarrierBox[2], p.x + 1); m_BarrierBox[3] = (std::max)(m_BarrierBox[3], p.y + 1);
        }
    for (int bi = 0; bi < (int)m_Barriers.size(); ++bi) {
        const SimBarrier& b = m_Barriers[bi];
        for (int e = 0; e < (int)b.EdgeHealth.size(); ++e) {
            const SimPoint& p = b.Points[e];
            const SimPoint& q = b.Points[(e + 1) % b.Points.size()];
            const int x0 = (int)std::floor((std::min)(p.x, q.x) / kCell) - 1, x1 = (int)std::floor((std::max)(p.x, q.x) / kCell) + 1;
            const int y0 = (int)std::floor((std::min)(p.y, q.y) / kCell) - 1, y1 = (int)std::floor((std::max)(p.y, q.y) / kCell) + 1;
            for (int cy = y0; cy <= y1; ++cy)
                for (int cx = x0; cx <= x1; ++cx) m_BarrierCells[BCell(cx, cy)].push_back({ bi, e });
        }
    }
}

bool SimulationEngine::BarrierCrossed(double ax, double ay, double bx, double by, int& barrier, int& panel, bool opaqueOnly) const {
    if (m_BarrierCells.empty()) return false;
    if ((std::max)(ax, bx) < m_BarrierBox[0] || (std::min)(ax, bx) > m_BarrierBox[2] ||
        (std::max)(ay, by) < m_BarrierBox[1] || (std::min)(ay, by) > m_BarrierBox[3]) return false;
    // Cells along the line (the index pads each panel by a cell, so samples half a cell apart see every panel).
    const double len = FastHypot(bx - ax, by - ay);
    const int steps = (std::max)(1, (int)std::ceil(len / (kCell * 0.5)));
    double best = 2.0;
    long long last = -1;
    for (int k = 0; k <= steps; ++k) {
        const double x = ax + (bx - ax) * k / steps, y = ay + (by - ay) * k / steps;
        const long long key = BCell((int)std::floor(x / kCell), (int)std::floor(y / kCell));
        if (key == last) continue;
        last = key;
        auto it = m_BarrierCells.find(key);
        if (it == m_BarrierCells.end()) continue;
        for (const auto& [bi, e] : it->second) {
            const SimBarrier& b = m_Barriers[bi];
            if (b.EdgeHealth[e] <= 0 || (opaqueOnly && !BARRIER_OPAQUE[b.Type])) continue;
            const SimPoint& p = b.Points[e]; const SimPoint& q = b.Points[(e + 1) % b.Points.size()];
            double t;
            if (SegCross(ax, ay, bx, by, p.x, p.y, q.x, q.y, t) && t < best) { best = t; barrier = bi; panel = e; }
        }
    }
    return best <= 1.0;
}

void SimulationEngine::BlockZombieAtBarriers(Zombie& z, double sx, double sy, double dt, bool damage) {
    if (m_Barriers.empty()) return;
    int bi = -1, e = -1;
    if (!BarrierCrossed(sx, sy, z.X, z.Y, bi, e)) return;
    const SimBarrier& b = m_Barriers[bi];
    const SimPoint& p = b.Points[e]; const SimPoint& q = b.Points[(e + 1) % b.Points.size()];
    const double ex = q.x - p.x, ey = q.y - p.y, el = FastHypot(ex, ey);
    double nx = 0, ny = 0;
    if (el > 1e-9) { nx = -ey / el; ny = ex / el; }
    const double side = (sx - p.x) * nx + (sy - p.y) * ny >= 0 ? 1.0 : -1.0;   // Normal towards the zombie's side
    // Slide along the panel: keep the part of the move parallel to it.
    double mx = z.X - sx, my = z.Y - sy;
    double tx = 0, ty = 0;
    if (el > 1e-9) { const double along = (mx * ex + my * ey) / el; tx = ex / el * along; ty = ey / el * along; }
    double cx = sx + tx, cy = sy + ty;
    // Keep off the panel's line.
    const double dist = (cx - p.x) * nx * side + (cy - p.y) * ny * side;
    if (dist < BARRIER_KEEP_OFF_METERS) { cx += nx * side * (BARRIER_KEEP_OFF_METERS - dist); cy += ny * side * (BARRIER_KEEP_OFF_METERS - dist); }
    int b2, e2;
    if (BarrierCrossed(sx, sy, cx, cy, b2, e2)) { cx = sx; cy = sy; }
    z.X = cx; z.Y = cy;
    if (damage) {
        std::lock_guard<std::mutex> lock(m_BarrierMutex);
        float& hp = m_Barriers[bi].EdgeHealth[e];
        if (hp > 0) {
            hp -= (float)(BARRIER_DAMAGE_PER_ZOMBIE_PER_HOUR * dt / 3600.0);
            if (hp <= 0) { hp = 0; m_BarriersChanged = true; }
        }
    }
}

int SimulationEngine::BarrierNear(double x, double y, double radius) const {
    int best = -1;
    double bestD = radius;
    for (int bi = 0; bi < (int)m_Barriers.size(); ++bi) {
        const SimBarrier& b = m_Barriers[bi];
        for (int e = 0; e < (int)b.EdgeHealth.size(); ++e) {
            const SimPoint& p = b.Points[e]; const SimPoint& q = b.Points[(e + 1) % b.Points.size()];
            const double ex = q.x - p.x, ey = q.y - p.y, l2 = ex * ex + ey * ey;
            const double t = l2 > 0 ? std::clamp(((x - p.x) * ex + (y - p.y) * ey) / l2, 0.0, 1.0) : 0.0;
            const double d = FastHypot(p.x + ex * t - x, p.y + ey * t - y);
            if (d < bestD) { bestD = d; best = bi; }
        }
    }
    return best;
}

void SimulationEngine::SerializeBarriers(SimArchive& ar, bool loading) {
    if (!loading) {
        ar << (std::uint64_t)m_Barriers.size() << m_NextBarrierID;
        for (const SimBarrier& b : m_Barriers) {
            ar << b.ID << (int)b.Type << b.Closed << b.MaxHealth << (std::uint64_t)b.Points.size();
            for (const SimPoint& p : b.Points) ar << p.x << p.y;
            ar << (std::uint64_t)b.EdgeHealth.size();
            for (float h : b.EdgeHealth) ar << h;
        }
        return;
    }
    std::uint64_t n = 0;
    ar >> n >> m_NextBarrierID;
    m_Barriers.assign((size_t)n, SimBarrier());
    for (SimBarrier& b : m_Barriers) {
        int type = 0; std::uint64_t np = 0, ne = 0;
        ar >> b.ID >> type >> b.Closed >> b.MaxHealth >> np;
        b.Type = (unsigned char)type;
        b.Points.resize((size_t)np);
        for (SimPoint& p : b.Points) ar >> p.x >> p.y;
        ar >> ne;
        b.EdgeHealth.resize((size_t)ne);
        for (float& h : b.EdgeHealth) ar >> h;
    }
    RebuildBarrierIndex();
    m_BarriersChanged = true;
}
