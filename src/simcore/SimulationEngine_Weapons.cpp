#include "SimulationEngine.h"

#include <cmath>
#include <cstdint>
#include <random>

// --- WEAPONS, NOISE AND COMBAT SKILL (docs/BEHAVIOR.md B.11-B.13) ---
// Modelled on the survival tactics of Max Brooks's The Zombie Survival Guide: gunfire draws the dead from far
// around, so people who have seen that happen keep guns for when they are badly outnumbered and otherwise use
// silent weapons: bows and crossbows at range, hand weapons up close. Training and experience count for a lot.
//
// - Choice (ChooseWeapon, each human update): a gun when the person hasn't learned to fear the noise (their
//   boldness is above their NoiseAversion) or is badly outnumbered; otherwise a bow if they have one. Sheltering
//   at home, they shoot only at a siege, preferring the bow.
// - Learning: zombies a gunshot draws (DeliverSounds) are counted on the shooter. When more zombies are about than
//   when they fired, within LESSON_WINDOW_SECONDS, the shooter learns (NoiseAversion). Families and groups share
//   what their most wary member knows, and while phones work the news spreads it further (ShareNoiseLessons).
// - Melee (ResolveCombat): a zombie reaching someone starts a fight the person can win (MeleeStrength).

namespace {
double Hash01(std::uint32_t a, std::uint32_t salt) {
    std::uint32_t h = a * 0x9E3779B1u ^ salt * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return (h >> 8) * (1.0 / 16777216.0);
}
}

double SimulationEngine::Boldness(int self) const { return Hash01((std::uint32_t)self, 0xB01Du); }

double SimulationEngine::MeleeWeaponFactor(const Human& h) const {
    if (!m_Params.UseWeaponTactics) return MELEE_WEAPON_IMPROVISED;   // Everyone fights with whatever is at hand
    return MELEE_SPECS[h.MeleeType < MW_TYPE_COUNT ? h.MeleeType : 0].Factor;
}

const GunSpec& SimulationEngine::GunOf(const Human& h) const {
    return GUN_SPECS[h.GunType > GUN_NONE && h.GunType < GUN_TYPE_COUNT ? h.GunType : GUN_HANDGUN];
}
const BowSpec& SimulationEngine::BowOf(const Human& h) const {
    return BOW_SPECS[h.BowType > BOW_NONE && h.BowType < BOW_TYPE_COUNT ? h.BowType : BOW_HUNTING];
}

// What kind of gun, bow or hand weapon someone finds in building bi (fixed per person and building).
unsigned char SimulationEngine::FoundGunType(int bi, int who) const {
    const double u = Hash01((std::uint32_t)who * 7919u + (std::uint32_t)bi, 0x6A7Du);
    const int poi = bi >= 0 && bi < (int)m_Buildings.size() ? m_Buildings[bi].Poi : 0;
    if (poi == POI_POLICE) return u < 0.5 ? GUN_HANDGUN : u < 0.8 ? GUN_SHOTGUN : GUN_RIFLE;
    if (poi == POI_GUN_SHOP) return u < 0.4 ? GUN_HANDGUN : u < 0.7 ? GUN_SHOTGUN : GUN_RIFLE;
    return u < 0.5 ? GUN_HANDGUN : u < 0.75 ? GUN_SHOTGUN : GUN_RIFLE;   // Homes
}
unsigned char SimulationEngine::FoundBowType(int bi, int who) const {
    const double u = Hash01((std::uint32_t)who * 7919u + (std::uint32_t)bi, 0xB0B0u);
    const int poi = bi >= 0 && bi < (int)m_Buildings.size() ? m_Buildings[bi].Poi : 0;
    return u < (poi == POI_GUN_SHOP ? 0.5 : HOME_CROSSBOW_SHARE) ? BOW_CROSSBOW : BOW_HUNTING;
}
unsigned char SimulationEngine::FoundMeleeType(int bi, int who) const {
    const double u = Hash01((std::uint32_t)who * 7919u + (std::uint32_t)bi, 0xA8E5u);
    const int poi = bi >= 0 && bi < (int)m_Buildings.size() ? m_Buildings[bi].Poi : 0;
    if (poi == POI_FIRE) return u < 0.7 ? MW_AXE : MW_CROWBAR;
    return u < 0.34 ? MW_CROWBAR : u < 0.67 ? MW_MACHETE : MW_AXE;
}

// Making weapons at home (UseWeaponCrafting): one item at a time; see CRAFT_* in SimConstants.h.
void SimulationEngine::Craft(Human& h, int self, double dtSeconds) {
    if (h.Age < CRAFT_MIN_AGE || h.IsPanicked || h.State == STATE_RESTING) return;
    const bool knowsBows = Hash01((std::uint32_t)self, 0xC4A7u) < CRAFT_BOW_KNOWHOW_SHARE || h.CombatSkill >= 0.5f;
    const bool seenThem = h.LastZombieSeenSeconds > -1e8 || h.NoiseAversion > 0.0f;   // Knows what is out there
    int want = CRAFT_NONE;
    if (h.MeleeType < MW_SPEAR && seenThem) want = CRAFT_SPEAR;
    else if (h.Bows == 0 && knowsBows && seenThem && (h.NoiseAversion >= CRAFT_BOW_AVERSION || h.NumGuns == 0)) want = CRAFT_BOW;
    else if (h.Bows > 0 && h.Arrows < MAX_CARRY_ARROWS) want = CRAFT_ARROWS;
    if (want == CRAFT_NONE) { h.CraftItem = CRAFT_NONE; h.CraftHours = 0.0f; return; }
    if (h.CraftItem != want) { h.CraftItem = (unsigned char)want; h.CraftHours = 0.0f; }
    const double skill = m_Params.UseCombatSkill ? h.CombatSkill : 0.0;
    h.CraftHours += (float)(dtSeconds / 3600.0 * (1.0 + skill));
    const double need = want == CRAFT_SPEAR ? CRAFT_SPEAR_HOURS : want == CRAFT_BOW ? CRAFT_BOW_HOURS : CRAFT_ARROW_HOURS;
    while (h.CraftHours >= need) {
        h.CraftHours -= (float)need;
        if (want == CRAFT_SPEAR) { h.MeleeType = MW_SPEAR; m_SpearsMade++; break; }
        if (want == CRAFT_BOW) { h.Bows = 1; h.BowType = BOW_HOMEMADE; m_BowsMade++; break; }
        h.Arrows++; m_ArrowsMade++;
        if (h.Arrows >= MAX_CARRY_ARROWS) break;
    }
}

double SimulationEngine::MeleeStrength(const Human& h) const {
    double age = 1.0;
    if (h.Age < MELEE_PRIME_MIN_AGE) age = 1.0 - (MELEE_PRIME_MIN_AGE - h.Age) * MELEE_YOUTH_LOSS_PER_YEAR;
    else if (h.Age > MELEE_PRIME_MAX_AGE) age = 1.0 - (h.Age - MELEE_PRIME_MAX_AGE) * MELEE_AGE_LOSS_PER_YEAR;
    age = (std::max)(0.2, age);
    const double health = (std::max)(0.1, (std::min)(1.0, h.HealthHP / 100.0));
    const double energy = 0.5 + 0.5 * (std::max)(0.0, (std::min)(1.0, h.Energy));
    const double skill = m_Params.UseCombatSkill ? 1.0 + 2.0 * h.CombatSkill : 1.0;
    return MeleeWeaponFactor(h) * age * health * energy * skill;
}

int SimulationEngine::MeleeCapacity(const Human& h) const {
    // Zombies at once they'd still expect to beat more often than not (win chance >= ~2/3).
    return (int)std::floor(std::sqrt(MeleeStrength(h) * MELEE_WIN_K * 0.5));
}

int SimulationEngine::ChooseWeapon(const Human& h, int self, int nClose, bool sheltered) const {
    const bool gun = h.NumGuns > 0 && h.AmmoCount > 0;
    if (!m_Params.UseWeaponTactics) return gun ? WEAPON_GUN : WEAPON_NONE;
    const bool bow = h.Bows > 0 && h.Arrows > 0;
    const bool lastResort = nClose >= LAST_RESORT_ZOMBIES;
    const bool gunOk = gun && (lastResort || Boldness(self) >= h.NoiseAversion);
    if (sheltered) {
        // At home: keep quiet unless besieged; then thin the siege out silently if possible.
        const int b = ShelterBuildingOf(h);
        const bool besieged = b >= 0 && m_Buildings[b].Besiegers > 0;
        const bool falling = b >= 0 && m_Buildings[b].Health < 0.3 * m_Buildings[b].MaxHealth;
        if (besieged && bow) return WEAPON_BOW;
        if (gun && (gunOk || (besieged && falling))) return WEAPON_GUN;
        return WEAPON_NONE;
    }
    if (gunOk) return WEAPON_GUN;
    if (bow) return WEAPON_BOW;
    return WEAPON_NONE;
}

void SimulationEngine::InitCombatProfile(Human& h, std::mt19937& rng) {
    std::uniform_real_distribution<double> u(0.0, 1.0);
    h.MeleeType = MW_NONE;
    if (h.Age >= CHILD_AGE) h.MeleeType = (unsigned char)(MW_KNIFE + (int)(u(rng) * 3) % 3);   // A kitchen knife, a hammer, a bat
    if (h.Age >= 18 && u(rng) < PROPER_MELEE_ADULT_CHANCE) h.MeleeType = (unsigned char)(MW_CROWBAR + (int)(u(rng) * 3) % 3);   // Crowbar, machete, axe
    h.GunType = GUN_NONE; h.BowType = BOW_NONE; h.CraftItem = CRAFT_NONE; h.CraftHours = 0.0f;
    h.CombatSkill = 0.0f;
    if (h.Age >= CHILD_AGE) {
        const bool trained = h.Age >= 18 && h.Age <= 70 && u(rng) < TRAINED_ADULT_CHANCE;   // Service, police, hunters
        h.CombatSkill = (float)(trained ? 0.5 + 0.4 * u(rng) : 0.15 * u(rng));
    }
    h.NoiseAversion = 0.0f;
}

void SimulationEngine::LearnFromFight(Human& h, double amount) {
    if (m_Params.UseCombatSkill) h.CombatSkill = (float)(h.CombatSkill + amount * (1.0 - h.CombatSkill));
}

// Every social update: families and groups pass on what their most wary member has learned about gunfire; while
// phones work, the news spreads it in proportion to how many have learned it. Also the CSV means.
void SimulationEngine::ShareNoiseLessons(double elapsedSeconds) {
    double sumA = 0.0, sumS = 0.0, sumArmed = 0.0, sumF = 0.0; long n = 0, learned = 0, armed = 0;
    for (const Human& h : Humans) {
        if (!h.IsActive || h.Age < CHILD_AGE) continue;
        sumA += h.NoiseAversion; sumS += h.CombatSkill; sumF += h.Fieldcraft; ++n;
        if (h.NoiseAversion > 0.5f) ++learned;
        if (h.NumGuns > 0) { sumArmed += h.NoiseAversion; ++armed; }
    }
    m_Stats.MeanNoiseAversion = n ? sumA / n : 0.0;
    m_Stats.MeanNoiseAversionArmed = armed ? sumArmed / armed : 0.0;
    m_Stats.MeanCombatSkill = n ? sumS / n : 0.0;
    m_Stats.MeanFieldcraft = n ? sumF / n : 0.0;
    m_Stats.LateStageDay = m_Params.LateStageDays > 0.0 ? m_Params.TotalSimDays + m_Params.CurrentTimeOfDay / 24.0 : 0.0;
    m_Stats.LateCollapsed = m_LateCollapsed;
    if (!m_Params.UseWeaponTactics || n == 0) return;
    auto share = [&](const std::vector<int>& members) {
        float most = 0.0f;
        for (int i : members) if (i >= 0 && i < (int)Humans.size() && Humans[i].IsActive) most = (std::max)(most, Humans[i].NoiseAversion);
        if (most <= 0.0f) return;
        for (int i : members) if (i >= 0 && i < (int)Humans.size() && Humans[i].IsActive) {
            float& a = Humans[i].NoiseAversion;
            a += (float)((most - a) * FAMILY_SHARE_PER_UPDATE);
        }
    };
    for (const SimFamily& f : m_Families) share(f.Members);
    for (const SimGroup& g : m_Groups) if (g.Active) share(g.Members);
    if (CommsUp() && learned > 0) {
        const double k = 1.0 - std::exp(-NEWS_SHARE_PER_DAY * ((double)learned / n) * elapsedSeconds / SECONDS_PER_DAY);
        for (Human& h : Humans) if (h.IsActive) h.NoiseAversion += (float)((1.0 - h.NoiseAversion) * k);
    }
}
