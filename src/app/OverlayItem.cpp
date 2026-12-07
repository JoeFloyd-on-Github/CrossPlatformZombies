#include "OverlayItem.h"

#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <algorithm>
#include <cmath>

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
const char* kGoals[] = { "", "Going home", "At home", "Find family", "Following", "Waiting", "Scavenging", "To shelter" };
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
    emit mapChanged();
}

void OverlayItem::Tick() {
    SimulationEngine* eng = m_Map && m_Map->controller() ? m_Map->controller()->engine() : nullptr;
    if (!eng) { if (m_Timeline.Current()) { m_Timeline.Reset(); m_Fx.clear(); m_LastFxStep = 0; update(); } return; }
    if (m_Timeline.Update(eng->GetSnapshot())) {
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
    const bool selected = m_Map->controller()->selectedHumanId() >= 0 || m_Map->controller()->selectedZombieId() >= 0;
    if (zoomedIn || selected || m_DrewSomething) update();
}

void OverlayItem::paint(QPainter* p) {
    m_DrewSomething = false;
    const RenderSnapshot* snap = m_Timeline.Current();
    if (!m_Map || !snap) return;
    SimController* ctl = m_Map->controller();
    const ViewSetup view = m_Map->guiView();
    const QRectF cull = boundingRect().adjusted(-40, -40, 40, 40);
    auto toScreen = [&](float x, float y, QPointF& out, float lift = 1.5f) {
        return view.Project(QVector3D(x, y, m_Map->TerrainZ(x, y) + lift), out);
    };
    p->setRenderHint(QPainter::Antialiasing);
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

    // Dropped resources: small squares (gun dark grey, water blue, food brown).
    for (const auto& r : snap->Resources) {
        QPointF s;
        if (!toScreen(r.X, r.Y, s, 0.5f) || !boundingRect().contains(s)) continue;
        const QColor c = r.Type == RES_GUN ? QColor(60, 60, 60) : r.Type == RES_WATER ? QColor(30, 120, 230) : QColor(150, 95, 40);
        p->setPen(QPen(Qt::white, 1)); p->setBrush(c);
        p->drawRect(QRectF(s.x() - 4, s.y() - 4, 8, 8));
    }

    // Labels, placed greedily so dense clusters show a readable subset; zombies first.
    if (!m_ShowLabels) return;
    struct Item { QPointF pos; QString text; QColor color; };
    std::vector<Item> items;
    for (const auto& z : snap->Zombies) {
        float x, y; m_Timeline.Display(z, x, y);
        QPointF s;
        if (!toScreen(x, y, s, 3.2f) || !boundingRect().contains(s)) continue;   // Above the figure's head
        items.push_back({ s, QString("%1\nHP %2  Decay %3%").arg(ZombieStateName(z.State)).arg(z.Health, 0, 'f', 0).arg(z.Decay * 100, 0, 'f', 0), QColor(150, 0, 0) });
        if ((int)items.size() > kMaxLabels) return;
    }
    for (const auto& h : snap->Humans) {
        float x, y; m_Timeline.Display(h, x, y);
        QPointF s;
        if (!toScreen(x, y, s, 3.2f) || !boundingRect().contains(s)) continue;   // Above the figure's head
        const char* goal = h.Goal < sizeof(kGoals) / sizeof(kGoals[0]) ? kGoals[h.Goal] : "";
        const auto& homes = m_Map->controller()->engine()->GetHomes();
        const QString addr = h.HomeID >= 0 && h.HomeID < (int)homes.size() ? "\n" + QString::fromStdString(homes[h.HomeID].Address) : QString();
        items.push_back({ s, QString("%1 %2%3 %4%5\nEnergy %6%  Food %7  Water %8").arg(HumanStateName(h.State)).arg(h.Sex == GENDER_FEMALE ? 'F' : 'M')
                                 .arg(int(h.Age)).arg(goal).arg(h.IsLeader ? " (leader)" : "").arg(h.Energy * 100, 0, 'f', 0)
                                 .arg(h.FoodDays, 0, 'f', 1).arg(h.WaterDays, 0, 'f', 1) + addr, QColor(20, 20, 20) });
        if ((int)items.size() > kMaxLabels) return;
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
