#pragma once
// 2D overlay over the 3D map, ported from the MFC view's DrawCombatOverlay and labels: engagement lines,
// shot tracers, hits/kills/bites (fading over a second), chase and flee indicators, entity labels when
// few enough are in view, and the selection marker. Projected with the same camera as the 3D view.
#include <QQuickPaintedItem>
#include <QElapsedTimer>
#include <deque>

#include "MapItem.h"
#include "SnapshotTimeline.h"

class OverlayItem : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(MapItem* map READ map WRITE setMap NOTIFY mapChanged)
    Q_PROPERTY(bool highlightCombat MEMBER m_HighlightCombat NOTIFY optionsChanged)
    Q_PROPERTY(bool showLabels MEMBER m_ShowLabels NOTIFY optionsChanged)
    Q_PROPERTY(bool showRoadNames MEMBER m_ShowRoadNames NOTIFY optionsChanged)
public:
    explicit OverlayItem(QQuickItem* parent = nullptr);
    void paint(QPainter* p) override;

    MapItem* map() const { return m_Map; }
    void setMap(MapItem* m);

signals:
    void mapChanged();
    void optionsChanged();

private:
    struct Fx { CombatEvent event; qint64 start; };

    void Tick();
    void DrawRoadNames(QPainter* p, const ViewSetup& view);
    void PaintScene(QPainter* p);
    void DrawGroupsAndTools(QPainter* p, const ViewSetup& view, const RenderSnapshot& snap);
    bool StreetVisible(float x, float y) const;

    MapItem* m_Map = nullptr;
    SnapshotTimeline m_Timeline;
    std::deque<Fx> m_Fx;
    unsigned long long m_LastFxStep = 0;
    QElapsedTimer m_Clock;
    bool m_HighlightCombat = true, m_ShowLabels = true, m_ShowRoadNames = true, m_DrewSomething = false;
};
