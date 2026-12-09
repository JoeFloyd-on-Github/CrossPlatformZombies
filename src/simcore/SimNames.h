#pragma once
// People's names (docs/BEHAVIOR.md A.13): a naming tradition per household, a family name shared by the household,
// a first name that fits the person's sex and generation, and sometimes a nickname, derived from the name
// ("Bob", "Pepe", "Dima", initials) or given for no particular reason ("Biscuit", "Pops"). Stored as indexes
// into the tables in SimNames.cpp; saves store the text so the tables can change.
#include <cstdint>
#include <random>
#include <string>

struct PersonName {
    static const unsigned short NONE = 0xFFFF;
    unsigned short First = NONE, Family = NONE, Nick = NONE;
    bool Valid() const { return First != NONE; }
};

namespace SimNames {
    int CultureCount();
    const char* CultureName(int culture);
    int PickCulture(std::mt19937& rng);
    int CultureOfFamily(unsigned short family);
    unsigned short PickFamily(int culture, std::mt19937& rng);
    // A first name for someone of this sex and age in a household of this tradition (children of immigrant
    // households sometimes get an English name).
    unsigned short PickFirst(int culture, bool female, int age, std::mt19937& rng);
    // NONE most of the time. skill: combat skill 0-1 (trained people get service nicknames).
    unsigned short PickNick(const PersonName& n, bool female, int age, double skill, std::mt19937& rng);

    std::string FirstText(const PersonName& n);
    std::string FamilyText(const PersonName& n, bool female);   // Inflected where the language does (Ivanov/Ivanova)
    std::string NickText(const PersonName& n);
    std::string Full(const PersonName& n, bool female);         // First "Nick" Family
    std::string Short(const PersonName& n);                     // Nick if any, else first name

    // Saved text back to indexes (NONE if the tables no longer have it).
    unsigned short FindFirst(const std::string& s);
    unsigned short FindFamily(const std::string& s);   // Masculine/base form
    unsigned short FindNick(const std::string& s, const PersonName& n);
    std::string FamilyBase(const PersonName& n);       // For saving
    std::string NickSaved(const PersonName& n);        // For saving ("" = none)

    // first + family + age: unique per person
    inline std::uint64_t Key(const PersonName& n, int age) { return ((std::uint64_t)n.First << 32) | ((std::uint64_t)n.Family << 8) | (std::uint64_t)(age & 0xFF); }
}
