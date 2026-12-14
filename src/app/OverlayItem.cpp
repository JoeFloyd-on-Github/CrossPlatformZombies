#include "OverlayItem.h"

#include <QPainter>
#include <QPainterPath>
#include <QTransform>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace {
constexpr qint64 kFxDurationMs = 1000;           // Combat effects fade over this much real time
constexpr int kMaxLabels = 100;                  // Labels only when fewer entities than this are in view

QColor Fade(QColor c, double t) { c.setAlphaF(std::clamp(1.0 - t, 0.0, 1.0)); return c; }

const char* HumanStateName(int s) {
    switch (s) {
    case STATE_UNAWARE: return "Unaware"; case STATE_HOME_STAY: return "Home"; case STATE_SCAVENGING: return "Scavenge";
    case STATE_FLEEING: return "Fleeing"; case STATE_COMMUTING: return "Commute"; case STATE_RETURNING: return "Return";
    case STATE_COMBAT: return "Combat"; case STATE_ROAMING: return "Roam"; case STATE_RESTING: return "Resting";
    case STATE_HIDING: return "Hiding";
    default: return "Unknown";
    }
}
const char* ZombieStateName(int s) {
    switch (s) {
    case Z_WANDERING: return "Wander"; case Z_HUNTING: return "Hunt"; case Z_FOLLOWING: return "Chase"; case Z_WAITING: return "Siege";
    default: return "Active";
    }
}
const char* kGoals[] = { "", "Going home", "At home", "Find family", "Following", "Waiting", "Scavenging", "To shelter", "To cache" };
} // namespace

OverlayItem::OverlayItem(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    m_Clock.start();
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &OverlayItem::Tick);
    t->start(16);
}

void OverlayItem::setMap(MapItem* m) {
    if (m == m_Map) return;
    m_Map = m;
    if (m) connect(m, &MapItem::cameraChanged, this, [this] { update(); });   // Road names follow the camera
    connect(this, &OverlayItem::optionsChanged, this, [this] { update(); });
    emit mapChanged();
}

void OverlayItem::Tick() {
    SimulationEngine* eng = m_Map && m_Map->controller() ? m_Map->controller()->engine() : nullptr;
    if (!eng) { if (m_Timeline.Current()) { m_Timeline.Reset(); m_Fx.clear(); m_LastFxStep = 0; update(); } return; }
    bool fresh = false;
    if (m_Timeline.Update(eng->GetSnapshot())) {
        fresh = true;
        const RenderSnapshot* s = m_Timeline.Current();
        if (s->StepNumber < m_LastFxStep) { m_Fx.clear(); m_LastFxStep = 0; }   // New world
        const qint64 now = m_Clock.elapsed();
        for (const auto& e : s->Events) if (e.StepNumber > m_LastFxStep) m_Fx.push_back({ e, now });
        m_LastFxStep = std::max(m_LastFxStep, s->StepNumber);
    }
    const qint64 now = m_Clock.elapsed();
    while (!m_Fx.empty() && (now - m_Fx.front().start > kFxDurationMs || m_Fx.size() > 3000)) m_Fx.pop_front();
    // Repaint only when there is (or just was) something to show.
    const bool zoomedIn = m_Map->viewWidthMeters() <= COMBAT_FOCUS_MAX_VIEW_METERS;
    SimController* c = m_Map->controller();
    const bool selected = c->selectedHumanId() >= 0 || c->selectedZombieId() >= 0 || c->selectedGroupId() >= 0 || c->multiCount() > 0
                          || !c->tool().isEmpty() || !m_Map->selectionBox().isEmpty() || !c->groups().isEmpty();
    if (zoomedIn || selected || m_DrewSomething || fresh) update();
}

// Road names along the roads: major roads (secondary and up) at any zoom, minor streets once the view is under
// kMinorNamesViewMeters across. Names are kept upright, drawn with a halo, never overlap, and a name isn't
// repeated within kRepeatPx of itself on screen.
void OverlayItem::DrawRoadNames(QPainter* p, const ViewSetup& view) {
    constexpr double kMinorNamesViewMeters = 2000.0, kMajorNamesViewMeters = 40000.0;
    constexpr int kMaxNames = 140;
    constexpr double kRepeatPx = 260.0;
    auto world = m_Map->controller() ? m_Map->controller()->meshes() : nullptr;
    if (!world || world->roadLabels.empty()) return;
    const double viewW = m_Map->viewWidthMeters();
    if (viewW > kMajorNamesViewMeters) return;
    const bool minor = viewW <= kMinorNamesViewMeters;

    // Candidate chunks: around the camera target, out to a few view widths (tilted views see far).
    const OrbitCamera& cam = m_Map->camera();
    const double reach = viewW * (cam.pitchDeg > 70 ? 0.8 : 2.0);
    const int g = world->labelGrid;
    const float R = world->radius;
    auto cellOf = [&](double v) { return std::clamp((int)((v + R) / render::kChunkMeters), 0, g - 1); };
    struct Cand { const render::RoadLabel* l; QPointF at; double dist; };
    std::vector<Cand> cands;
    const QRectF screen = boundingRect().adjusted(20, 20, -20, -20);
    for (int cy = cellOf(cam.targetY - reach); cy <= cellOf(cam.targetY + reach); ++cy)
        for (int cx = cellOf(cam.targetX - reach); cx <= cellOf(cam.targetX + reach); ++cx)
            for (int idx : world->labelCells[(size_t)cy * g + cx]) {
                const render::RoadLabel& l = world->roadLabels[idx];
                if (!l.major && !minor) continue;
                QPointF s;
                if (!StreetVisible(l.x, l.y)) continue;
                if (!view.Project(QVector3D(l.x, l.y, world->height.At(l.x, l.y) + 0.5f), s) || !screen.contains(s)) continue;
                cands.push_back({ &l, s, std::hypot(l.x - cam.targetX, l.y - cam.targetY) });
            }
    // Major roads first, then nearest to the centre of the view.
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        return a.l->major != b.l->major ? a.l->major > b.l->major : a.dist < b.dist;
    });

    QFont majorFont = p->font(); majorFont.setPixelSize(13); majorFont.setBold(true);
    QFont minorFont = p->font(); minorFont.setPixelSize(11);
    std::vector<QPolygonF> placed;
    std::vector<std::pair<QString, QPointF>> named;
    int drawn = 0;
    for (const Cand& c : cands) {
        if (drawn >= kMaxNames) break;
        const QString name = QString::fromStdString(c.l->name);
        bool repeat = false;
        for (const auto& [n, at] : named) if (n == name && QLineF(at, c.at).length() < kRepeatPx) { repeat = true; break; }
        if (repeat) continue;
        // Screen direction of the road at the anchor, flipped to keep text upright.
        QPointF ahead;
        if (!view.Project(QVector3D(c.l->x + c.l->dx * 20.0f, c.l->y + c.l->dy * 20.0f, world->height.At(c.l->x, c.l->y) + 0.5f), ahead)) continue;
        double ang = std::atan2(ahead.y() - c.at.y(), ahead.x() - c.at.x()) * 180.0 / PI;
        if (ang > 90) ang -= 180; else if (ang < -90) ang += 180;
        const QFont& font = c.l->major ? majorFont : minorFont;
        const QFontMetricsF fm(font);
        const double w = fm.horizontalAdvance(name) + 6, h = fm.height() + 2;
        QTransform t;
        t.translate(c.at.x(), c.at.y()); t.rotate(ang);
        const QPolygonF box = t.map(QPolygonF(QRectF(-w / 2, -h / 2, w, h)));
        const QRectF bb = box.boundingRect();
        if (std::any_of(placed.begin(), placed.end(), [&](const QPolygonF& o) {
                return o.boundingRect().intersects(bb) && !o.intersected(box).isEmpty(); })) continue;
        placed.push_back(box);
        named.push_back({ name, c.at });
        ++drawn;

        p->save();
        p->setTransform(t, true);
        QPainterPath path;
        path.addText(-fm.horizontalAdvance(name) / 2, fm.ascent() / 2 - 1, font, name);
        p->setPen(QPen(QColor(255, 255, 255, 230), c.l->major ? 3.5 : 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->setBrush(Qt::NoBrush);
        p->drawPath(path);                                        // Halo
        p->setPen(Qt::NoPen);
        p->setBrush(c.l->major ? QColor(70, 50, 20) : QColor(55, 55, 65));
        p->drawPath(path);
        p->restore();
    }
}

// Street view: overlay marks only for what the viewer could actually see. Near eye level, use the simulation's own
// sight line (buildings and terrain block it); from higher up, just a distance limit.
bool OverlayItem::StreetVisible(float x, float y) const {
    const OrbitCamera& cam = m_Map->camera();
    if (!cam.street) return true;
    const float d = std::hypot(x - cam.targetX, y - cam.targetY);
    if (cam.eyeHeight > 6.0f) return d <= 1500.0f;
    if (d > 300.0f) return false;
    SimulationEngine* eng = m_Map->controller() ? m_Map->controller()->engine() : nullptr;
    return !eng || eng->SightCheck(cam.targetX, cam.targetY, x, y, false) >= 0.0;
}

void OverlayItem::paint(QPainter* p) {
    PaintScene(p);
    // Groups, picks and map tools on top of the labels.
    if (!m_Map || !m_Map->controller() || !m_Map->controller()->loaded()) return;
    if (const RenderSnapshot* snap = m_Timeline.Current()) {
        p->setRenderHint(QPainter::Antialiasing);
        DrawGroupsAndTools(p, m_Map->guiView(), *snap);
    }
}

void OverlayItem::PaintScene(QPainter* p) {
    m_DrewSomething = false;
    if (!m_Map || !m_Map->controller() || !m_Map->controller()->loaded()) return;
    const ViewSetup view = m_Map->guiView();
    p->setRenderHint(QPainter::Antialiasing);
    if (m_ShowRoadNames) DrawRoadNames(p, view);   // Needs only the world, not a snapshot
    const RenderSnapshot* snap = m_Timeline.Current();
    if (!snap) return;
    SimController* ctl = m_Map->controller();
    const QRectF cull = boundingRect().adjusted(-40, -40, 40, 40);
    auto toScreen = [&](float x, float y, QPointF& out, float lift = 1.5f) {
        return StreetVisible(x, y) && view.Project(QVector3D(x, y, m_Map->TerrainZ(x, y) + lift), out);
    };
    const bool zoomedIn = m_Map->viewWidthMeters() <= COMBAT_FOCUS_MAX_VIEW_METERS;

    // Selection marker (any zoom).
    auto marker = [&](float x, float y, QColor c) {
        QPointF s;
        if (!toScreen(x, y, s)) return;
        p->setPen(QPen(c, 3)); p->setBrush(Qt::NoBrush);
        p->drawEllipse(s, 11, 11);
        p->drawLine(s + QPointF(0, -18), s + QPointF(0, -12)); p->drawLine(s + QPointF(0, 18), s + QPointF(0, 12));
        p->drawLine(s + QPointF(-18, 0), s + QPointF(-12, 0)); p->drawLine(s + QPointF(18, 0), s + QPointF(12, 0));
        m_DrewSomething = true;
    };
    for (const auto& h : snap->Humans) if (h.ID == ctl->selectedHumanId()) { float x, y; m_Timeline.Display(h, x, y); marker(x, y, QColor(255, 200, 0)); }
    for (const auto& z : snap->Zombies) if (z.ID == ctl->selectedZombieId()) { float x, y; m_Timeline.Display(z, x, y); marker(x, y, QColor(255, 200, 0)); }

    if (!zoomedIn) return;
    m_DrewSomething = true;
    const qint64 now = m_Clock.elapsed();

    if (m_HighlightCombat) {
        // Chase: dashed orange from a hunting zombie to the human it sees; dotted grey to the last known
        // position when it has lost sight and is following.
        for (const auto& z : snap->Zombies) {
            if (z.State != Z_HUNTING && z.State != Z_FOLLOWING) continue;
            float x, y; m_Timeline.Display(z, x, y);
            QPointF a, b;
            if (!toScreen(x, y, a) || !toScreen(z.TargetX, z.TargetY, b) || (!cull.contains(a) && !cull.contains(b))) continue;
            p->setPen(QPen(z.State == Z_HUNTING ? QColor(255, 120, 0) : QColor(110, 110, 110), 1.5, z.State == Z_HUNTING ? Qt::DashLine : Qt::DotLine));
            p->drawLine(a, b);
        }
        // Flee: blue arrow along a fleeing human's heading.
        p->setPen(QPen(QColor(0, 110, 220), 2));
        for (const auto& h : snap->Humans) {
            if (h.State != STATE_FLEEING) continue;
            const float len = std::hypot(h.DirX, h.DirY);
            if (len < 1e-6f) continue;
            float x, y; m_Timeline.Display(h, x, y);
            QPointF a, b;
            const float ahead = std::max(8.0f, float(m_Map->viewWidthMeters()) * 0.012f);
            if (!toScreen(x, y, a) || !cull.contains(a) || !toScreen(x + h.DirX / len * ahead, y + h.DirY / len * ahead, b)) continue;
            p->drawLine(a, b);
            const QPointF d = (b - a) / std::max(1e-3, std::hypot((b - a).x(), (b - a).y()));
            for (double ang : { 2.6, -2.6 }) {
                const QPointF barb(d.x() * std::cos(ang) - d.y() * std::sin(ang), d.x() * std::sin(ang) + d.y() * std::cos(ang));
                p->drawLine(b, b + barb * 6);
            }
        }
        // Hiding: a green bracket around people keeping out of a zombie's sight.
        p->setPen(QPen(QColor(40, 140, 60), 2)); p->setBrush(Qt::NoBrush);
        for (const auto& h : snap->Humans) {
            if (h.State != STATE_HIDING) continue;
            float x, y; m_Timeline.Display(h, x, y);
            QPointF a;
            if (!toScreen(x, y, a) || !cull.contains(a)) continue;
            p->drawArc(QRectF(a.x() - 8, a.y() - 8, 16, 16), 30 * 16, 120 * 16);
            p->drawArc(QRectF(a.x() - 8, a.y() - 8, 16, 16), 210 * 16, 120 * 16);
        }
        // Engagements: solid red line and ring for an armed human firing at a zombie.
        p->setPen(QPen(QColor(220, 0, 0), 2)); p->setBrush(Qt::NoBrush);
        for (const auto& l : snap->Links) {
            QPointF a, b;
            if (!toScreen(l.HumanX, l.HumanY, a) || !toScreen(l.ZombieX, l.ZombieY, b) || (!cull.contains(a) && !cull.contains(b))) continue;
            p->drawLine(a, b);
            p->drawEllipse(a, 9, 9);
        }
        // Recent events, fading out.
        for (const Fx& fx : m_Fx) {
            const CombatEvent& e = fx.event;
            QPointF from, to;
            if (!toScreen(e.FromX, e.FromY, from) || !toScreen(e.ToX, e.ToY, to) || (!cull.contains(from) && !cull.contains(to))) continue;
            const double t = double(now - fx.start) / kFxDurationMs;
            const double w = std::max(1.0, 4.0 * (1.0 - t));
            if (e.Type == CEV_BITE) {
                p->setPen(QPen(Fade(QColor(160, 0, 200), t), w + 1)); p->setBrush(Qt::NoBrush);
                const double r = 9 + 18 * t;
                p->drawEllipse(from, r, r);
                continue;
            }
            p->setPen(QPen(Fade(e.Type == CEV_SHOT_MISS ? QColor(255, 210, 0) : QColor(255, 90, 0), t), w));
            p->drawLine(from, to);
            if (t < 0.35) { p->setPen(Qt::NoPen); p->setBrush(Fade(QColor(255, 230, 0), t)); p->drawEllipse(from, 4, 4); }
            if (e.Type == CEV_SHOT_HIT) {
                p->setPen(QPen(Fade(QColor(230, 0, 0), t), 2)); p->setBrush(Qt::NoBrush);
                p->drawEllipse(to, 6 + 6 * t, 6 + 6 * t);
            } else if (e.Type == CEV_ZOMBIE_DOWN) {
                p->setPen(QPen(Fade(QColor(140, 0, 0), t), 3));
                p->drawLine(to + QPointF(-7, -7), to + QPointF(7, 7)); p->drawLine(to + QPointF(7, -7), to + QPointF(-7, 7));
            }
        }
    }

    // Things on the ground: a marker each (weapons diamonds, supplies squares, bigger for more), fading out as the
    // map's 3D pile grows big enough on screen to see.
    static const QColor kItemColors[RES_TYPE_COUNT] = { QColor(60, 60, 60), QColor(30, 120, 230), QColor(150, 95, 40), QColor(200, 160, 60),
                                                        QColor(90, 120, 50), QColor(200, 60, 40), QColor(150, 150, 165) };
    std::vector<std::pair<QPointF, const RenderResource*>> itemsSeen;
    for (const auto& r : snap->Resources) {
        QPointF s, sx, sy;
        if (!toScreen(r.X, r.Y, s, 0.3f) || !boundingRect().contains(s)) continue;
        itemsSeen.push_back({ s, &r });
        double ppm = 0.0;   // Pixels per metre there
        if (toScreen(r.X + 1.0f, r.Y, sx, 0.3f)) ppm = std::max(ppm, std::hypot(sx.x() - s.x(), sx.y() - s.y()));
        if (toScreen(r.X, r.Y + 1.0f, sy, 0.3f)) ppm = std::max(ppm, std::hypot(sy.x() - s.x(), sy.y() - s.y()));
        const double fade = std::clamp((28.0 - ppm) / 20.0, 0.0, 1.0);
        if (fade <= 0.0) continue;
        const bool weapon = r.Type == RES_GUN || r.Type == RES_BOW || r.Type == RES_MELEE;
        const double size = std::clamp(3.0 + (weapon ? 1.0 : 0.9 * std::log10(std::max(1.0f, r.Amount) * (r.Type == RES_WATER || r.Type == RES_FOOD ? 10.0 : 1.0))), 3.0, 7.0);
        QColor c = r.Type >= 0 && r.Type < RES_TYPE_COUNT ? kItemColors[r.Type] : QColor(150, 95, 40);
        c.setAlphaF(fade);
        QColor edge = Qt::white; edge.setAlphaF(fade);
        p->setPen(QPen(edge, 1)); p->setBrush(c);
        if (weapon) {
            const QPointF d[4] = { s + QPointF(0, -size - 1), s + QPointF(size + 1, 0), s + QPointF(0, size + 1), s + QPointF(-size - 1, 0) };
            p->drawPolygon(d, 4);
        } else {
            p->drawRect(QRectF(s.x() - size, s.y() - size, 2 * size, 2 * size));
        }
    }

    // Labels, placed greedily so dense clusters show a readable subset; zombies first.
    if (!m_ShowLabels) return;
    struct Item { QPointF pos; QString text; QColor color; };
    std::vector<Item> items;
    for (const auto& z : snap->Zombies) {
        float x, y; m_Timeline.Display(z, x, y);
        QPointF s;
        if (!toScreen(x, y, s, 3.2f) || !boundingRect().contains(s)) continue;   // Above the figure's head
        const QString was = z.Name.Valid() ? QString::fromStdString(SimNames::Full(z.Name, z.FormerSex == GENDER_FEMALE)) + "\n" : QString();
        items.push_back({ s, was + QString("%1\nHP %2  Decay %3%").arg(ZombieStateName(z.State)).arg(z.Health, 0, 'f', 0).arg(z.Decay * 100, 0, 'f', 0), QColor(150, 0, 0) });
        if ((int)items.size() > kMaxLabels) return;
    }
    for (const auto& h : snap->Humans) {
        float x, y; m_Timeline.Display(h, x, y);
        QPointF s;
        if (!toScreen(x, y, s, 3.2f) || !boundingRect().contains(s)) continue;   // Above the figure's head
        const char* goal = h.Goal < sizeof(kGoals) / sizeof(kGoals[0]) ? kGoals[h.Goal] : "";
        const auto& homes = m_Map->controller()->engine()->GetHomes();
        const QString addr = h.HomeID >= 0 && h.HomeID < (int)homes.size() ? "\n" + QString::fromStdString(homes[h.HomeID].Address) : QString();
        const QString name = h.Name.Valid() ? QString::fromStdString(SimNames::Full(h.Name, h.Sex == GENDER_FEMALE)) + "\n" : QString();
        items.push_back({ s, name + QString("%1 %2%3 %4%5\nEnergy %6%  Food %7  Water %8").arg(HumanStateName(h.State)).arg(h.Sex == GENDER_FEMALE ? 'F' : 'M')
                                 .arg(int(h.Age)).arg(goal).arg(h.IsLeader ? " (leader)" : "").arg(h.Energy * 100, 0, 'f', 0)
                                 .arg(h.FoodDays, 0, 'f', 1).arg(h.WaterDays, 0, 'f', 1) + addr, QColor(20, 20, 20) });
        if ((int)items.size() > kMaxLabels) return;
    }
    for (const auto& [s, r] : itemsSeen) {   // What a pile is, and how much: "Shotgun, 50 rounds", "Water, 20.0 person-days"
        QString text = QString::fromStdString(SimulationEngine::ItemName(r->Type, r->Kind));
        if (r->Type != RES_MELEE && r->Amount >= (r->Type == RES_WATER || r->Type == RES_FOOD ? 0.05f : 1.0f))
            text += "\n" + QString::fromStdString(SimulationEngine::ItemAmountText(r->Type, r->Amount));
        items.push_back({ s + QPointF(0, -6), text, QColor(20, 50, 110) });
        if ((int)items.size() > kMaxLabels) break;
    }
    QFont f = p->font(); f.setPixelSize(11); p->setFont(f);
    const QFontMetricsF fm(f);
    std::vector<QRectF> placed;
    for (const Item& it : items) {
        QRectF r = fm.boundingRect(QRectF(0, 0, 400, 100), Qt::AlignLeft, it.text);
        r.moveTopLeft(it.pos + QPointF(8, -r.height() - 4));
        r.adjust(-3, -2, 3, 2);
        if (std::any_of(placed.begin(), placed.end(), [&](const QRectF& o) { return o.intersects(r); })) continue;
        placed.push_back(r);
        p->setPen(Qt::NoPen); p->setBrush(QColor(255, 255, 255, 200));
        p->drawRoundedRect(r, 3, 3);
        p->setPen(it.color);
        p->drawText(r.adjusted(3, 2, -3, -2), Qt::AlignLeft, it.text);
    }
}

// Groups (badges at each group's middle; the selected group's members ringed, its leader starred), the people picked
// with the selection box, the box itself while it is drawn, and the map tools' outline in progress.
void OverlayItem::DrawGroupsAndTools(QPainter* p, const ViewSetup& view, const RenderSnapshot& snap) {
    SimController* ctl = m_Map->controller();
    auto toScreen = [&](float x, float y, QPointF& out, float lift = 1.5f) {
        return view.Project(QVector3D(x, y, m_Map->TerrainZ(x, y) + lift), out);
    };
    const double viewW = m_Map->viewWidthMeters();
    QFont f = p->font(); f.setPixelSize(11); f.setBold(true); p->setFont(f);
    const QFontMetricsF fm(f);

    // People picked with the box: cyan rings.
    const auto& multi = ctl->multiSelection();
    const int gid = ctl->selectedGroupId();
    const auto& members = ctl->groupMembers();
    if (!multi.empty() || gid >= 0) {
        std::unordered_set<int> picked(multi.begin(), multi.end()), inGroup(members.begin(), members.end());
        int leader = -1;
        for (const RenderGroup& g : snap.Groups) if (g.ID == gid) leader = g.Leader;
        for (const auto& h : snap.Humans) {
            const bool a = picked.count(h.ID) > 0, b = inGroup.count(h.ID) > 0;
            if (!a && !b) continue;
            float x, y; m_Timeline.Display(h, x, y);
            QPointF s;
            if (!toScreen(x, y, s) || !boundingRect().adjusted(-20, -20, 20, 20).contains(s)) continue;
            const QColor c = a ? QColor(0, 200, 230) : QColor(255, 150, 0);
            p->setPen(QPen(QColor(0, 0, 0, 120), 4)); p->setBrush(Qt::NoBrush);
            p->drawEllipse(s, 8, 8);
            p->setPen(QPen(c, 2));
            p->drawEllipse(s, 8, 8);
            if (h.ID == leader) {   // A star above the leader
                QPolygonF star;
                for (int k = 0; k < 10; ++k) {
                    const double ang = -3.14159265358979 / 2 + k * 3.14159265358979 / 5, r = k % 2 ? 3.5 : 8.0;
                    star << s + QPointF(std::cos(ang) * r, std::sin(ang) * r - 18);
                }
                p->setPen(QPen(Qt::black, 1)); p->setBrush(QColor(255, 210, 0));
                p->drawPolygon(star);
            }
            m_DrewSomething = true;
        }
    }

    // Group badges: name and size at each group's middle (the selected one highlighted, with a ring round its spread).
    if (viewW <= 8000.0) {
        std::vector<QRectF> placed;
        std::vector<const RenderGroup*> order;
        for (const RenderGroup& g : snap.Groups) order.push_back(&g);
        std::sort(order.begin(), order.end(), [&](const RenderGroup* a, const RenderGroup* b) {
            if ((a->ID == gid) != (b->ID == gid)) return a->ID == gid;
            return a->Members > b->Members; });
        int shown = 0;
        for (const RenderGroup* g : order) {
            const bool sel = g->ID == gid;
            if (!sel && (shown >= 60 || (viewW > 3000.0 && g->Members < 6))) continue;
            QPointF s;
            if (!toScreen(g->X, g->Y, s, 2.0f) || !boundingRect().contains(s)) continue;
            if (sel && g->Radius > 1.0f) {   // Ring round the group's spread
                QPointF e;
                if (toScreen(g->X + g->Radius, g->Y, e, 2.0f)) {
                    const double r = std::hypot(e.x() - s.x(), e.y() - s.y());
                    p->setPen(QPen(QColor(255, 150, 0, 200), 2, Qt::DashLine)); p->setBrush(QColor(255, 150, 0, 25));
                    p->drawEllipse(s, r, r);
                }
            }
            const QString text = QString("%1  (%2)").arg(QString::fromStdString(g->Name)).arg(g->Members);
            QRectF r = fm.boundingRect(text);
            r.moveCenter(s + QPointF(0, -26));
            r.adjust(-6, -3, 6, 3);
            if (!sel && std::any_of(placed.begin(), placed.end(), [&](const QRectF& o) { return o.intersects(r); })) continue;
            placed.push_back(r);
            ++shown;
            p->setPen(QPen(sel ? QColor(200, 100, 0) : QColor(60, 60, 60), sel ? 2 : 1));
            p->setBrush(sel ? QColor(255, 236, 200, 235) : (g->PlayerMade ? QColor(220, 240, 255, 220) : QColor(255, 255, 255, 200)));
            p->drawRoundedRect(r, 4, 4);
            p->drawLine(QPointF(s.x(), r.bottom()), s);
            p->setPen(sel ? QColor(140, 60, 0) : QColor(30, 30, 30));
            p->drawText(r, Qt::AlignCenter, text);
            m_DrewSomething = true;
        }
    }

    // Map tools: the outline so far, a rubber line to the pointer.
    const QString tool = ctl->tool();
    if (!tool.isEmpty()) {
        static const QColor kBarrier[6] = { QColor(190, 160, 100), QColor(160, 170, 180), QColor(150, 100, 50), QColor(110, 80, 40), QColor(120, 140, 150), QColor(200, 200, 195) };
        const QColor c = tool == "barrier" ? kBarrier[std::clamp(ctl->toolType(), 0, 5)] : QColor(20, 20, 20);
        std::vector<QPointF> pts;
        for (const SimPoint& q : ctl->toolPoints()) { QPointF s; if (toScreen(float(q.x), float(q.y), s, 0.5f)) pts.push_back(s); }
        if (tool == "cable" && snap.Generators) {
            const int g = ctl->toolGenerator();
            if (g >= 0 && g < (int)snap.Generators->size()) { QPointF s; if (toScreen((*snap.Generators)[g].X, (*snap.Generators)[g].Y, s, 0.5f)) pts.push_back(s); }
        }
        double hx, hy;
        QPointF hover;
        const bool hasHover = ctl->toolHover(hx, hy) && toScreen(float(hx), float(hy), hover, 0.5f);
        p->setBrush(Qt::NoBrush);
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            p->setPen(QPen(QColor(0, 0, 0, 140), 7)); p->drawLine(pts[i], pts[i + 1]);
            p->setPen(QPen(c, 4)); p->drawLine(pts[i], pts[i + 1]);
        }
        if (hasHover && !pts.empty() && tool != "home" && tool != "generator") {
            p->setPen(QPen(c, 2, Qt::DashLine)); p->drawLine(pts.back(), hover);
        }
        p->setPen(QPen(Qt::black, 1)); p->setBrush(c);
        for (size_t i = 0; i < pts.size(); ++i) p->drawEllipse(pts[i], i == 0 && tool == "barrier" && pts.size() >= 3 ? 7 : 4, i == 0 && tool == "barrier" && pts.size() >= 3 ? 7 : 4);
        if (hasHover) {   // Cursor marker
            p->setPen(QPen(Qt::white, 2)); p->setBrush(Qt::NoBrush);
            p->drawEllipse(hover, 6, 6);
        }
        m_DrewSomething = true;
    }

    // The selection box being drawn.
    const QRectF box = m_Map->selectionBox().normalized();
    if (!box.isEmpty()) {
        p->setPen(QPen(QColor(0, 170, 220), 1.5, Qt::DashLine)); p->setBrush(QColor(0, 170, 220, 40));
        p->drawRect(box);
        m_DrewSomething = true;
    }
}
