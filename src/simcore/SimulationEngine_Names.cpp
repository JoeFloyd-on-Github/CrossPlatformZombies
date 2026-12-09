#include "SimulationEngine.h"

// People's names (SimNames.h). A household shares a naming tradition and a family name; each person gets a first
// name for their sex and generation, sometimes a nickname. No two people share first name, family name and age.
// Zombies keep the name of the person they were; the first zombies get names as well (they were people too).

void SimulationEngine::NameHuman(Human& h, int culture, unsigned short family, std::mt19937& rng) {
    const bool female = h.Sex == GENDER_FEMALE;
    PersonName n;
    n.Family = family;
    for (int tries = 0; tries < 64; ++tries) {
        n.First = SimNames::PickFirst(culture, female, h.Age, rng);
        if (!m_NameKeys.count(SimNames::Key(n, h.Age))) break;
        if (tries == 40) n.Family = SimNames::PickFamily(culture, rng);   // Crowded: a cousin's branch of the family
    }
    m_NameKeys.insert(SimNames::Key(n, h.Age));
    n.Nick = SimNames::PickNick(n, female, h.Age, m_Params.UseCombatSkill ? h.CombatSkill : 0.0, rng);
    h.Name = n;
}

void SimulationEngine::AssignNames() {
    std::mt19937 rng(0x4E414D45u ^ (unsigned)Humans.size() * 2654435761u);
    m_NameKeys.clear();
    for (const Human& h : Humans) if (h.Name.Valid()) m_NameKeys.insert(SimNames::Key(h.Name, h.Age));
    // A family's tradition and name: from any member already named, else new.
    std::vector<int> famCulture(m_Families.size(), -1);
    std::vector<unsigned short> famName(m_Families.size(), PersonName::NONE);
    for (const Human& h : Humans)
        if (h.Name.Valid() && h.FamilyID >= 0 && h.FamilyID < (int)m_Families.size() && famName[h.FamilyID] == PersonName::NONE) {
            famName[h.FamilyID] = h.Name.Family;
            famCulture[h.FamilyID] = SimNames::CultureOfFamily(h.Name.Family);
        }
    for (Human& h : Humans) {
        if (h.Name.Valid()) continue;
        int culture; unsigned short family;
        if (h.FamilyID >= 0 && h.FamilyID < (int)m_Families.size()) {
            if (famCulture[h.FamilyID] < 0) {
                famCulture[h.FamilyID] = SimNames::PickCulture(rng);
                famName[h.FamilyID] = SimNames::PickFamily(famCulture[h.FamilyID], rng);
            }
            culture = famCulture[h.FamilyID]; family = famName[h.FamilyID];
        }
        else { culture = SimNames::PickCulture(rng); family = SimNames::PickFamily(culture, rng); }
        NameHuman(h, culture, family, rng);
    }
    for (Zombie& z : Zombies) {
        if (z.Name.Valid()) continue;
        Human tmp;   // Who they were: an adult of either sex
        tmp.Sex = std::uniform_int_distribution<int>(0, 1)(rng) ? GENDER_FEMALE : GENDER_MALE;
        tmp.Age = std::uniform_int_distribution<int>(18, 75)(rng);
        const int culture = SimNames::PickCulture(rng);
        NameHuman(tmp, culture, SimNames::PickFamily(culture, rng), rng);
        z.Name = tmp.Name; z.FormerAge = (unsigned char)tmp.Age; z.FormerSex = (unsigned char)tmp.Sex;
    }
}

std::string SimulationEngine::DisplayName(const Human& h) const {
    if (!h.Name.Valid()) return "Human " + std::to_string(h.ID);
    return SimNames::Full(h.Name, h.Sex == GENDER_FEMALE);
}

std::string SimulationEngine::DisplayName(const Zombie& z) const {
    if (!z.Name.Valid()) return "Zombie " + std::to_string(z.ID);
    return "Zombie: " + SimNames::Full(z.Name, z.FormerSex == GENDER_FEMALE);
}
