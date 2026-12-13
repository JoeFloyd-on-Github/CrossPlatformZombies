// Deaths and the risen dead (SimParams::UseDeadRise; docs/GROUP-POLITICS-DECISIONS.md P4; BEHAVIOR.md A.15).
// Everyone carries the infection. A bite turns its victim at once; anyone else who dies with their brain intact lies
// as a corpse and rises 15-60 minutes later, unless someone deals with the body first. A zombie that rises indoors is
// inside that building: it hunts the people there and leaves by the door when none are left.
#include "SimulationEngine.h"
#include <algorithm>
#include <cmath>

void SimulationEngine::ZombieFromHuman(const Human& h, double x, double y, int building) {
    SpawnZombieAt(x, y);   // May reallocate Zombies
    Zombie& nz = Zombies.back();   // Keeps their name
    nz.Name = h.Name; nz.OriginalHumanID = h.ID;
    nz.FormerAge = (unsigned char)std::clamp(h.Age, 0, 255); nz.FormerSex = (unsigned char)h.Sex;
    if (m_Params.UseDeadRise && building >= 0 && building < (int)m_Buildings.size() && !m_Buildings[building].IsDestroyed) {
        nz.InsideBuilding = building;
        if (building < (int)m_IndoorZombieAt.size()) m_IndoorZombieAt[building] = 1;
    }
}

void SimulationEngine::KillHuman(Human& h, int cause, double headChance) {
    if (!h.IsActive) return;   // Already dead
    const int building = IsInside(h) ? h.InsideBuilding : -1;
    h.IsActive = false;
    h.IsInfected = true;
    switch (cause) {
    case DEATH_BITE:
        m_Stats.DeathsBitten++;
        for (int s = 0; s < h.NumGroups; ++s) {   // Zombie pressure on their groups (UseGroupStanding)
            const int gid = h.Groups[s].GroupID;
            if (gid >= 0 && gid < (int)m_Groups.size()) m_Groups[gid].BitesSinceUpdate++;
        }
        break;
    case DEATH_THIRST: m_Stats.DeathsThirst++; break;
    case DEATH_HUNGER: m_Stats.DeathsHunger++; break;
    case DEATH_HUMAN: m_Stats.DeathsByHumans++; break;
    default: m_Stats.DeathsOther++; break;
    }
    DropLoot(h);
    if (cause == DEATH_BITE) { ZombieFromHuman(h, h.X, h.Y, building); return; }   // The bite turns them at once
    h.State = STATE_DEAD;
    if (!m_Params.UseDeadRise) {
        // As before: the thirsty and starving turn at once (outdoors); people killed by people, or by the editor, stay dead.
        if (cause == DEATH_THIRST || cause == DEATH_HUNGER) ZombieFromHuman(h, h.X, h.Y, -1);
        return;
    }
    if (headChance > 0.0 && std::uniform_real_distribution<double>(0.0, 1.0)(rng) < headChance) { m_Stats.HeadKills++; return; }
    Corpse c;
    c.X = h.X; c.Y = h.Y;
    c.HumanID = h.ID;
    c.Building = building;
    c.RiseDay = NowDay() + std::uniform_real_distribution<double>(DEAD_RISE_MIN_MINUTES, DEAD_RISE_MAX_MINUTES)(rng) / 1440.0;
    m_Corpses.push_back(c);
}

// Runs once a step, after deaths: someone near a corpse (in the same building, or both outdoors) deals with it;
// otherwise it rises when its time comes.
void SimulationEngine::UpdateCorpses(double dtSeconds) {
    if (m_Corpses.empty()) { m_Stats.CorpsesPending = 0; return; }
    const double now = NowDay();
    for (Corpse& c : m_Corpses) {
        if (!c.Active) continue;
        if (c.Building >= 0 && m_Buildings[c.Building].IsDestroyed) c.Building = -1;
        // Someone able, calm and close by spends a minute on it. The grid may be a tick behind, so search a little
        // wider and check real positions.
        bool tended = false;
        m_HumanNearGrid.ForEachNearest(c.X, c.Y, BODY_NOTICE_METERS + 20.0, [&](int hi, double) {
            const Human& p = Humans[hi];
            if (!p.IsActive || p.IsInfected || p.Age < BODY_DEAL_MIN_AGE) return BODY_NOTICE_METERS + 20.0;
            if (p.State == STATE_FLEEING || p.State == STATE_COMBAT || p.State == STATE_HIDING) return BODY_NOTICE_METERS + 20.0;
            if ((IsInside(p) ? p.InsideBuilding : -1) != c.Building) return BODY_NOTICE_METERS + 20.0;
            if (FastHypot(p.X - c.X, p.Y - c.Y) > BODY_NOTICE_METERS) return BODY_NOTICE_METERS + 20.0;
            tended = true;
            return 0.0;
        }, SimProfile::Q_OTHER);
        if (tended) {
            c.WorkSeconds += dtSeconds;
            if (c.WorkSeconds >= BODY_DEAL_SECONDS) { c.Active = false; m_Stats.BodiesDealtWith++; continue; }
        }
        if (now < c.RiseDay) continue;
        c.Active = false;
        m_Stats.DeadRisen++;
        if (c.HumanID >= 0 && c.HumanID < (int)Humans.size()) {
            const Human& h = Humans[c.HumanID];
            ZombieFromHuman(h, c.X, c.Y, c.Building);
            AttackEvent ae;
            ae.HumanID = h.ID; ae.ZombieID = Zombies.back().ID;
            ae.X = c.X; ae.Y = c.Y;
            ae.HumanSurvived = false;
            ae.Description = c.Building >= 0 ? "Rose from the dead indoors" : "Rose from the dead";
            m_AttackLog.push_back(ae);
        }
    }
    m_Corpses.erase(std::remove_if(m_Corpses.begin(), m_Corpses.end(), [](const Corpse& c) { return !c.Active; }), m_Corpses.end());
    m_Stats.CorpsesPending = (long)m_Corpses.size();
}

// Which buildings have a zombie inside (start of a step; zombies that rose indoors). People there aren't sheltered.
void SimulationEngine::MarkIndoorZombies() {
    long n = 0;
    bool any = false;
    for (const Zombie& z : Zombies) if (z.IsActive && z.InsideBuilding >= 0) { any = true; break; }
    if (!any && m_IndoorZombieAt.empty()) { m_Stats.ZombiesIndoors = 0; return; }
    m_IndoorZombieAt.assign(m_Buildings.size(), 0);
    for (Zombie& z : Zombies) {
        if (!z.IsActive || z.InsideBuilding < 0) continue;
        if (z.InsideBuilding >= (int)m_Buildings.size() || m_Buildings[z.InsideBuilding].IsDestroyed) { z.InsideBuilding = -1; continue; }
        m_IndoorZombieAt[z.InsideBuilding] = 1;
        ++n;
    }
    if (n == 0) m_IndoorZombieAt.clear();
    m_Stats.ZombiesIndoors = n;
}
