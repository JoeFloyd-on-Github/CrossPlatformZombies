#pragma once
// Tracks the previous and latest render snapshots and how far display time has moved between them, the
// same scheme as the MFC view's GetDisplaySnapshot. Used by the renderer (agent instances) and the
// overlay (lines and labels), each with its own instance.
#include <algorithm>
#include <chrono>
#include <memory>
#include <vector>

#include "SimTypes.h"

class SnapshotTimeline {
public:
    using clock = std::chrono::steady_clock;

    // Returns true when a new snapshot arrived.
    bool Update(std::shared_ptr<const RenderSnapshot> latest) {
        if (!latest || latest == m_Cur) return false;
        const auto now = clock::now();
        const bool advanced = m_Cur && latest->StepNumber > m_Cur->StepNumber;
        const double measured = m_Cur ? std::chrono::duration<double>(now - m_Arrival).count() : 0.0;
        m_Prev = advanced ? m_Cur : nullptr;   // Not after a reload or a jump backwards
        m_Cur = std::move(latest);
        m_Arrival = now;
        // Glide over the real time until the next step is due (bounded so a pause doesn't stretch it).
        m_Interval = m_Cur->PacingSeconds > 0.0 ? m_Cur->PacingSeconds : std::min(0.25, measured);
        Index(m_Prev ? &m_Prev->Humans : nullptr, m_PrevHuman);
        Index(m_Prev ? &m_Prev->Zombies : nullptr, m_PrevZombie);
        return true;
    }
    void Reset() { m_Cur.reset(); m_Prev.reset(); m_PrevHuman.clear(); m_PrevZombie.clear(); }

    const RenderSnapshot* Current() const { return m_Cur.get(); }
    const RenderSnapshot* Previous() const { return m_Prev.get(); }
    double Alpha() const {
        if (!m_Prev || m_Interval <= 1e-4) return 1.0;
        return std::clamp(std::chrono::duration<double>(clock::now() - m_Arrival).count() / m_Interval, 0.0, 1.0);
    }
    // Position in the previous snapshot (falls back to the given current position).
    void PrevHuman(const RenderHuman& h, float& x, float& y) const { Lookup(m_Prev ? &m_Prev->Humans : nullptr, m_PrevHuman, h, x, y); }
    void PrevZombie(const RenderZombie& z, float& x, float& y) const { Lookup(m_Prev ? &m_Prev->Zombies : nullptr, m_PrevZombie, z, x, y); }
    // Interpolated display position.
    template <typename E> void Display(const E& e, float& x, float& y) const {
        float px, py;
        if constexpr (std::is_same_v<E, RenderHuman>) PrevHuman(e, px, py); else PrevZombie(e, px, py);
        const float a = (float)Alpha();
        x = px + (e.X - px) * a; y = py + (e.Y - py) * a;
    }

private:
    template <typename V> static void Index(const V* items, std::vector<int>& idx) {
        idx.clear();
        if (!items) return;
        int maxId = -1;
        for (const auto& e : *items) maxId = std::max(maxId, e.ID);
        idx.assign(size_t(maxId + 1), -1);
        for (int i = 0; i < (int)items->size(); ++i) if ((*items)[i].ID >= 0) idx[(*items)[i].ID] = i;
    }
    template <typename V, typename E> static void Lookup(const V* items, const std::vector<int>& idx, const E& e, float& x, float& y) {
        x = e.X; y = e.Y;
        if (items && e.ID >= 0 && e.ID < (int)idx.size() && idx[e.ID] >= 0) { x = (*items)[idx[e.ID]].X; y = (*items)[idx[e.ID]].Y; }
    }

    std::shared_ptr<const RenderSnapshot> m_Cur, m_Prev;
    clock::time_point m_Arrival;
    double m_Interval = 0.1;
    std::vector<int> m_PrevHuman, m_PrevZombie;
};
