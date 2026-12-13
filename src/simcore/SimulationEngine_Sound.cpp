#include "SimulationEngine.h"

#include <cmath>
#include <cstdint>
#include <random>

// --- SOUNDS: MOANS, GUNSHOTS, BREAK-INS (docs/BEHAVIOR.md B.8, B.9) ---
// Zombies that see someone moan (UpdateZombieSlice); people shooting (ResolveCombat) and forcing doors (TryEnter)
// make noise. Each tick's sounds are handed out after its zombie phase, once the zombie grid holds everyone's
// new position. What the hearers do takes effect at their own next update (a moan spreads through a horde one
// hop per hearer's tick); the order sounds are handed out in only decides between moans at equal distance.
//
// A hearer:
//   - besieging (Z_WAITING): a gunshot or break-in stirs its interest in the siege back to 1 (UseSiegeDrive);
//     moans don't (hunting zombies nearby would otherwise keep every siege going). It stays at the walls.
//   - hunting (it sees someone): ignores sounds.
//   - otherwise, a gunshot or break-in clears its boredom with a building it gave up on. A gunshot also draws it
//     (UseWeaponTactics): it heads for the shot for GUNSHOT_FOLLOW_SECONDS, unless it is already heading somewhere
//     nearer, and counts on the shooter's ZombiesDrawn (the lesson they may learn). A moan it hasn't heard before
//     (per wave) sends it towards the moan the same way, and with MOAN_RELAY_CHANCE it moans in turn at its next
//     update.
//
// People (UseHearingAvoidance) hear moans and gunshots in the same range and remember the nearest recent one
// (HeardX/Y): routes keep clear of it, and walking or running without a route turns away from it.

namespace {
// Uniform [0, 1) from (zombie, wave): the relay decision needs no shared random state.
double Hash01(int a, int b) {
    std::uint32_t h = (std::uint32_t)a * 0x9E3779B1u ^ ((std::uint32_t)b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return (h >> 8) * (1.0 / 16777216.0);
}
}

void SimulationEngine::DeliverSounds() {
    long drawnTotal = 0, heard = 0, replans = 0;
    auto heads = [&](Zombie& z, const SoundEvent& e, double dNew, double seconds) {
        if (z.State == Z_FOLLOWING && z.WaitTimer > 0.0 && dNew >= FastHypot(z.LastSeenX - z.X, z.LastSeenY - z.Y)) return false;
        z.State = Z_FOLLOWING;
        z.FollowingSound = true;
        z.TargetHumanID = -1;
        z.LastSeenX = e.X; z.LastSeenY = e.Y;
        z.WaitTimer = seconds;
        return true;
    };
    auto hear = [&](const SoundEvent& e) {
        const double r = e.Radius, r2 = r * r;
        int drawn = 0, drawnInSight = 0;
        const Human* shooter = e.Kind == SOUND_GUNSHOT && e.Source >= 0 && e.Source < (int)Humans.size() ? &Humans[e.Source] : nullptr;
        const double shooterSees = shooter ? GetDetectionRange(false, GetGridIdx(shooter->X, shooter->Y)) : 0.0;
        m_ZombieOcc.ForEachNear(e.X, e.Y, r, [&](int j) {
            if (e.Kind == SOUND_MOAN && j == e.Source) return;   // Source: a zombie for moans, a person for gunshots
            Zombie& z = Zombies[j];
            if (!z.IsActive) return;
            const double dx = z.X - e.X, dy = z.Y - e.Y, d2 = dx * dx + dy * dy;
            if (d2 > r2) return;
            if (m_Params.UseDecayWeakens) {   // Decay dulls its hearing too
                const double keep = (std::max)(0.0, 1.0 - z.Degradation);
                if (d2 > r2 * keep * keep) return;
            }
            if (z.State == Z_WAITING) {
                if (m_Params.UseSiegeDrive && e.Kind != SOUND_MOAN) z.SiegeDrive = 1.0;
                return;
            }
            if (z.State == Z_HUNTING) return;
            if (e.Kind != SOUND_MOAN) {
                z.SiegeBoredSeconds = 0.0;
                if (e.Kind == SOUND_GUNSHOT && m_Params.UseWeaponTactics && heads(z, e, std::sqrt(d2), GUNSHOT_FOLLOW_SECONDS)) {
                    ++drawn;
                    if (shooter && FastHypot(z.X - shooter->X, z.Y - shooter->Y) <= shooterSees) ++drawnInSight;
                }
                return;
            }
            if (!m_Params.UseMoans || z.MoanWave == e.Wave) return;
            z.MoanWave = e.Wave;
            heads(z, e, std::sqrt(d2), MOAN_FOLLOW_SECONDS);
            if (Hash01(j, e.Wave) < MOAN_RELAY_CHANCE) z.PendingMoanWave = e.Wave;
        }, SimProfile::Q_SOUND);
        if (m_Params.UseHearingAvoidance && (e.Kind == SOUND_MOAN || e.Kind == SOUND_GUNSHOT)) {
            const double now = SimSeconds();
            m_HumanGrid.ForEachNear(e.X, e.Y, r, [&](int j) {
                if (e.Kind == SOUND_GUNSHOT && j == e.Source) return;   // Their own shot
                Human& h = Humans[j];
                if (!h.IsActive) return;
                const double dx = h.X - e.X, dy = h.Y - e.Y, d2 = dx * dx + dy * dy;
                if (d2 > r2) return;
                const double d = std::sqrt(d2);
                const bool fresh = now - h.HeardSeconds < HEARD_MEMORY_SECONDS;
                const double oldD = fresh ? FastHypot(h.HeardX - h.X, h.HeardY - h.Y) : 1e300;
                if (d > oldD + HEARD_SAME_METERS) return;   // Already keeping away from something nearer
                const bool moved = !fresh || FastHypot(h.HeardX - e.X, h.HeardY - e.Y) > HEARD_SAME_METERS;
                h.HeardX = e.X; h.HeardY = e.Y; h.HeardSeconds = now; h.HeardKind = e.Kind;
                ++heard;
                // A route under way that passes near the new sound (and doesn't end there anyway): plan it again.
                if (moved && !h.Route.empty() && h.RouteIndex < (int)h.Route.size() &&
                    FastHypot(h.RouteGoalX - e.X, h.RouteGoalY - e.Y) > HEARD_AVOID_METERS) {
                    for (int k = h.RouteIndex; k < (int)h.Route.size(); ++k) {
                        if (FastHypot(h.Route[k].x - e.X, h.Route[k].y - e.Y) > HEARD_AVOID_METERS) continue;
                        h.Route.clear(); h.RouteIndex = 0; h.RouteReplanCooldown = 0.0;
                        ++replans;
                        break;
                    }
                }
            }, SimProfile::Q_SOUND);
        }
        if (drawn > 0 && shooter) {
            // The shooter sees the zombies in sight turn towards the shot and learns at once; the rest count if they
            // show up within LESSON_WINDOW_SECONDS (UpdateHumanSlice).
            Human& s = Humans[e.Source];
            if (drawnInSight > 0) s.NoiseAversion += (float)((1.0 - s.NoiseAversion) * (1.0 - std::exp(-LEARN_PER_ZOMBIE_DRAWN * drawnInSight)));
            s.ZombiesDrawn += drawn - drawnInSight;
            drawnTotal += drawn;
        }
    };
    for (auto& v : m_SoundSlices) { for (const SoundEvent& e : v) hear(e); v.clear(); }
    {
        std::lock_guard<std::mutex> lock(m_SoundMutex);
        for (const SoundEvent& e : m_Sounds) hear(e);
        m_Sounds.clear();
    }
    if (drawnTotal) m_ZombiesDrawnThisStep += drawnTotal;
    if (heard) m_HeardThisStep += heard;
    if (replans) m_SoundReplansThisStep += replans;
}

bool SimulationEngine::HeardDanger(const Human& h, double& towardX, double& towardY, double& weight) const {
    if (!m_Params.UseHearingAvoidance) return false;
    const double age = SimSeconds() - h.HeardSeconds;
    if (age >= HEARD_MEMORY_SECONDS) return false;
    const double dx = h.HeardX - h.X, dy = h.HeardY - h.Y, d = FastHypot(dx, dy);
    if (d >= HEARD_STEER_METERS) return false;
    weight = (1.0 - age / HEARD_MEMORY_SECONDS) * (1.0 - d / HEARD_STEER_METERS);
    if (d < 1e-6) { towardX = 0; towardY = 0; return weight > 0.0; }
    towardX = dx / d; towardY = dy / d;
    return weight > 0.0;
}

void SimulationEngine::SteerFromSound(const Human& h, double& dirX, double& dirY) const {
    double sx, sy, w;
    if (!HeardDanger(h, sx, sy, w)) return;
    const double toward = dirX * sx + dirY * sy;
    if (toward <= 0.0) return;   // Already heading away from it
    // Remove up to twice the part of the heading that points at the sound: at full weight, straight at it turns
    // straight away; at the side, along the side.
    double nx = dirX - 2.0 * w * toward * sx, ny = dirY - 2.0 * w * toward * sy;
    double l = FastHypot(nx, ny);
    if (l < 1e-6) { nx = -sy; ny = sx; l = 1.0; }
    dirX = nx / l; dirY = ny / l;
}

bool SimulationEngine::SiegeLosesInterest(Zombie& z, double dt, std::mt19937& rng) {
    const double halfLife = (std::max)(1.0, m_Params.SiegeDriveHalfLifeMinutes * 60.0);
    z.SiegeDrive *= std::exp(-0.6931471805599453 * dt / halfLife);
    const double rate = SIEGE_QUIT_RATE_PER_SECOND * (1.0 - z.SiegeDrive);
    if (std::uniform_real_distribution<double>(0.0, 1.0)(rng) >= 1.0 - std::exp(-rate * dt)) return false;
    z.SiegeDrive = 0.0;
    z.SiegeBoredSeconds = SIEGE_BORED_SECONDS;
    m_SiegesAbandoned.fetch_add(1, std::memory_order_relaxed);
    return true;
}
