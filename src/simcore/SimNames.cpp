#include "SimNames.h"

#include <unordered_map>
#include <vector>

// Name tables. Shares of each tradition roughly follow the US population (English-language names include
// Irish, German, Italian, Polish and Scandinavian family names). Within each tradition first names follow its
// own customs and are written the way they usually are in the US (Korean and Chinese given name first).
namespace {
enum Culture { C_ENGLISH, C_SPANISH, C_CHINESE, C_INDIAN, C_VIETNAMESE, C_KOREAN, C_ARABIC, C_RUSSIAN, C_COUNT };
const char* const CULTURE_NAMES[C_COUNT] = { "English", "Spanish", "Chinese", "Indian", "Vietnamese", "Korean", "Arabic", "Russian" };
const double CULTURE_WEIGHTS[C_COUNT] = { 0.60, 0.18, 0.04, 0.04, 0.03, 0.03, 0.04, 0.04 };
const double IMMIGRANT_CHILD_ENGLISH_NAME = 0.35;   // Under 30 in a non-English household: an English first name
const unsigned short NICK_INITIALS = 0x8000;         // Nick: initials, worked out from the name

enum Era : unsigned char { ERA_ANY = 0, ERA_OLDER = 1, ERA_MIDDLE = 2, ERA_YOUNGER = 3 };   // 55+, 30-54, under 30
struct FirstList { unsigned char Culture, Female, Era; const char* Names; };
const FirstList FIRST_LISTS[] = {
    { C_ENGLISH, 0, ERA_OLDER, "James Robert John Michael William David Richard Charles Joseph Thomas Donald Gary Larry Kenneth "
      "Ronald Dennis Gerald Harold Walter Raymond Frank George Edward Steven Paul Mark Bruce Roger Wayne Carl Earl Ralph Eugene "
      "Howard Arthur Douglas Glenn Russell Leonard Stanley Curtis Willie Clarence Vernon" },
    { C_ENGLISH, 1, ERA_OLDER, "Mary Patricia Linda Barbara Elizabeth Susan Margaret Dorothy Nancy Karen Betty Helen Sandra Donna "
      "Carol Sharon Deborah Judith Brenda Pamela Cynthia Diane Joyce Janet Gloria Frances Shirley Joan Evelyn Ruth Martha "
      "Beverly Denise Debra Kathleen Marilyn Cheryl Theresa Gail Lorraine Bernice Loretta Gwendolyn" },
    { C_ENGLISH, 0, ERA_MIDDLE, "Michael Christopher Matthew Joshua Andrew Daniel Ryan Brandon Justin Kevin Jason Eric Brian "
      "Jeffrey Scott Timothy Jeremy Aaron Adam Sean Travis Shawn Derek Marcus Darnell Andre Terrell Jamal Nicholas Jonathan "
      "Benjamin Samuel Nathan Anthony Joseph David James Robert" },
    { C_ENGLISH, 1, ERA_MIDDLE, "Jennifer Jessica Ashley Amanda Sarah Stephanie Melissa Nicole Heather Amy Michelle Lisa Angela "
      "Kimberly Amber Tiffany Crystal Danielle Rebecca Erin Christina Kelly Monica Tamika Latoya Shannon Laura Andrea Rachel "
      "Katherine Elizabeth Megan Lauren Courtney Brittany" },
    { C_ENGLISH, 0, ERA_YOUNGER, "Jacob Ethan Noah Liam Mason Logan Lucas Aiden Jayden Caleb Elijah Owen Wyatt Hunter Dylan Austin "
      "Tyler Jordan Isaiah Xavier Malik Benjamin Samuel Alexander Nathan Jonathan Zachary Connor Cole Gavin Henry Oliver Carter "
      "Grayson Jaxon Michael Matthew Daniel Andre" },
    { C_ENGLISH, 1, ERA_YOUNGER, "Emily Hannah Madison Olivia Emma Ava Sophia Abigail Chloe Grace Zoe Harper Avery Brooklyn Aaliyah "
      "Destiny Jasmine Imani Kayla Brianna Alexis Samantha Taylor Morgan Victoria Natalie Leah Mia Isabella Lily Ella Addison "
      "Riley Elizabeth Sarah" },
    { C_SPANISH, 0, ERA_ANY, "José Juan Luis Carlos Jorge Miguel Francisco Alejandro Javier Diego Ricardo Fernando Eduardo Roberto "
      "Antonio Manuel Mateo Santiago Emiliano Pedro Raúl Sergio Andrés Ignacio Enrique" },
    { C_SPANISH, 1, ERA_ANY, "María Guadalupe Ana Sofía Valentina Camila Isabella Lucía Gabriela Daniela Carmen Rosa Teresa Patricia "
      "Elena Alejandra Mariana Ximena Adriana Verónica Dolores Rocío Paola Beatriz Claudia" },
    { C_CHINESE, 0, ERA_ANY, "Wei Jun Hao Lei Jie Tao Ming Qiang Yong Jian Bo Zhiwei Haoran Yuxuan Zihao Chen Kai Peng" },
    { C_CHINESE, 1, ERA_ANY, "Mei Xiu Ying Jing Hui Yan Lan Fang Xinyi Yutong Ziyi Wen Ling Xiaoling Yuna Qian Lihua Shu" },
    { C_INDIAN, 0, ERA_ANY, "Arjun Rahul Vikram Rohan Aditya Sanjay Amit Raj Anil Suresh Ravi Karan Nikhil Vivek Aarav Ishaan Manoj Deepak" },
    { C_INDIAN, 1, ERA_ANY, "Priya Ananya Kavya Divya Pooja Neha Sunita Lakshmi Deepa Meera Anjali Shreya Riya Nisha Asha Kiran Swati Radha" },
    { C_VIETNAMESE, 0, ERA_ANY, "Minh Duc Hung Tuan Long Huy Khoa Phuc Quang Thanh Bao Dung Hieu Nam Vinh Khang" },
    { C_VIETNAMESE, 1, ERA_ANY, "Linh Lan Mai Hoa Huong Thao Trang Ngoc Phuong Thu Hanh Vy Nhi Tam Yen Diep" },
    { C_KOREAN, 0, ERA_ANY, "Min-jun Seo-jun Ji-ho Joon-young Dong-hyun Sung-min Jae-won Hyun-woo Tae-yang Young-ho Sang-woo "
      "Jin-woo Kyung-soo Byung-hoon" },
    { C_KOREAN, 1, ERA_ANY, "Ji-woo Seo-yeon Min-ji Su-bin Ha-eun Ji-yeon Eun-ji Hye-jin Yoo-na Soo-jin Mi-kyung Young-hee Jung-ah Na-young" },
    { C_ARABIC, 0, ERA_ANY, "Mohammed Ahmed Omar Ali Khalid Youssef Hassan Ibrahim Karim Tariq Samir Faisal Rami Ziad Bilal Nabil" },
    { C_ARABIC, 1, ERA_ANY, "Fatima Aisha Layla Mariam Noor Yasmin Huda Rania Salma Leila Amira Dalia Hana Zainab Lina Samira" },
    { C_RUSSIAN, 0, ERA_ANY, "Alexei Dmitri Sergei Ivan Mikhail Nikolai Andrei Vladimir Yuri Pavel Artem Maxim Oleg Boris Igor Alexander" },
    { C_RUSSIAN, 1, ERA_ANY, "Anna Natalia Olga Tatiana Elena Irina Svetlana Yulia Ekaterina Marina Anastasia Daria Sofia Ksenia Vera Galina" },
};
struct FamilyList { unsigned char Culture; const char* Names; };   // Repeats make a name more common
const FamilyList FAMILY_LISTS[] = {
    { C_ENGLISH, "Smith Smith Johnson Johnson Williams Williams Brown Brown Jones Jones Miller Davis Wilson Anderson Taylor Thomas "
      "Moore Martin Jackson Thompson White Harris Clark Lewis Robinson Walker Young Allen King Wright Scott Hill Green Adams Baker "
      "Nelson Carter Mitchell Roberts Turner Phillips Campbell Parker Evans Edwards Collins Stewart Morris Murphy Cook Rogers "
      "Morgan Cooper Peterson Reed Bailey Bell Kelly Howard Ward Cox Richardson Wood Watson Brooks Bennett Gray Hughes Price "
      "Sanders Myers Long Ross Foster Powell Jenkins Perry Russell Sullivan Fisher Henderson Coleman Simmons Patterson Jordan "
      "Reynolds Hamilton Graham Wallace Hayes Ford Marshall Owens Schmidt Mueller Weber Becker O'Brien O'Connor Gallagher Rossi "
      "Russo Romano Esposito Bianchi Kowalski Novak Larson Olson Hansen Nielsen" },
    { C_SPANISH, "García García Rodríguez Rodríguez Martínez Hernández Hernández López González Pérez Sánchez Ramírez Torres Flores "
      "Rivera Gómez Díaz Reyes Morales Cruz Ortiz Gutiérrez Chávez Ramos Ruiz Mendoza Vargas Castillo Jiménez Moreno Romero "
      "Herrera Medina Aguilar Delgado Vega" },
    { C_CHINESE, "Wang Wang Li Li Zhang Zhang Liu Chen Chen Yang Huang Zhao Wu Zhou Xu Sun Ma Zhu Hu Guo Lin He" },
    { C_INDIAN, "Patel Patel Patel Shah Sharma Gupta Reddy Rao Iyer Desai Mehta Joshi Nair Agarwal Chopra Malhotra Kapoor Verma Bhatt Pillai" },
    { C_VIETNAMESE, "Nguyen Nguyen Nguyen Nguyen Tran Tran Le Le Pham Hoang Phan Vu Dang Bui Do Ho Ngo Duong Ly" },
    { C_KOREAN, "Kim Kim Kim Lee Lee Park Park Choi Jung Kang Cho Yoon Jang Lim Han Oh Seo Shin Kwon" },
    { C_ARABIC, "Haddad Khalil Hassan Ahmed Ali Mansour Saleh Nasser Aziz Farah Hamdan Khoury Rahman Abboud Darwish Sabbagh" },
    { C_RUSSIAN, "Ivanov Smirnov Kuznetsov Popov Volkov Sokolov Petrov Morozov Novikov Fedorov Pavlov Orlov Zaitsev Lebedev Kozlov Belov" },
};
// Nicknames from a first name: "Name:Nick,Nick;..."
const char* const DERIVED_NICKS =
    "Robert:Bob,Rob,Bobby;William:Bill,Will,Billy;Richard:Rick,Rich;James:Jim,Jimmy,Jamie;John:Johnny,Jack;Michael:Mike,Mikey;"
    "Charles:Charlie,Chuck;Joseph:Joe,Joey;Thomas:Tom,Tommy;Donald:Don,Donnie;Kenneth:Ken,Kenny;Ronald:Ron,Ronnie;Gerald:Gerry;"
    "Harold:Hal,Harry;Walter:Walt;Raymond:Ray;Frank:Frankie;Edward:Ed,Eddie,Ted;Steven:Steve;Douglas:Doug;Leonard:Leo,Lenny;"
    "Stanley:Stan;Arthur:Art;Eugene:Gene;Christopher:Chris,Topher;Matthew:Matt;Joshua:Josh;Andrew:Andy,Drew;Daniel:Dan,Danny;"
    "Nicholas:Nick,Nicky;Jacob:Jake;Benjamin:Ben,Benji;Samuel:Sam,Sammy;Alexander:Alex,Xander,Sasha;Nathan:Nate;Jonathan:Jon,Jonny;"
    "Zachary:Zach;Elijah:Eli;Patricia:Pat,Patty,Trish;Elizabeth:Liz,Beth,Lizzie;Margaret:Maggie,Peggy,Meg;Barbara:Barb;"
    "Susan:Sue,Suzy;Deborah:Deb,Debbie;Judith:Judy;Pamela:Pam;Cynthia:Cindy;Kathleen:Kathy;Katherine:Kate,Kat,Katie;"
    "Jennifer:Jen,Jenny;Jessica:Jess;Stephanie:Steph;Melissa:Missy,Mel;Samantha:Sam;Victoria:Vicky,Tori;Kimberly:Kim;"
    "Danielle:Dani;Abigail:Abby;Dorothy:Dot,Dottie;Theresa:Tess,Terry;Gloria:Glo;Beverly:Bev;Frances:Fran;Amanda:Mandy;"
    "Natalie:Nat;Olivia:Liv;Madison:Maddie;Alexis:Lexi;Brianna:Bri;Isabella:Bella,Izzy;Gwendolyn:Gwen;"
    "José:Pepe;Francisco:Paco,Pancho;Guadalupe:Lupe;Alejandro:Alex,Jando;Eduardo:Lalo;Roberto:Beto;Antonio:Toño,Tony;"
    "Manuel:Manny,Manolo;Ricardo:Ricky;Fernando:Nando;Javier:Javi;Santiago:Santi;Ignacio:Nacho;Enrique:Kike;Gabriela:Gaby;"
    "Daniela:Dani;Alejandra:Ale;Teresa:Tere;Verónica:Vero;Mariana:Mari;Valentina:Vale;Dolores:Lola;"
    "Alexei:Lyosha;Dmitri:Dima;Sergei:Seryozha;Ivan:Vanya;Mikhail:Misha;Nikolai:Kolya;Vladimir:Volodya,Vova;Pavel:Pasha;"
    "Maxim:Max;Anna:Anya;Natalia:Natasha;Tatiana:Tanya;Ekaterina:Katya;Svetlana:Sveta;Anastasia:Nastya;Daria:Dasha;Elena:Lena;"
    "Irina:Ira;Sofia:Sonya;Olga:Olya;Galina:Galya;Mohammed:Mo,Hamoudi;Ibrahim:Abe;Youssef:Joe;Khalid:Kal;Vikram:Vik;Aditya:Adi;"
    "Nikhil:Nik;Rohan:Ro;Priya:Pri;Ananya:Anu;Lakshmi:Lucky;Haoran:Hao;Xiaoling:Ling";
// Nicknames for no reason in particular, by who gets them.
const char* const NICKS_KID = "Peanut,Bean,Squirt,Tater Tot,Bug,Pickle,Button,Sprout,Munchkin,Tiny,Scooter,Gizmo,Noodle,Chipmunk";
const char* const NICKS_ANY = "Lucky,Ace,Red,Shorty,Stretch,Slim,Moose,Tank,Biscuit,Pockets,Twitch,Sparky,Turbo,Waffles,Socks,"
    "Rocket,Smiley,Duke,Buzz,Ziggy,Hot Sauce,Butterfingers,Mumbles,Sunshine,Professor,Coach,Boots,Scout,Snooze,Doodle,Captain,"
    "Bones,Sketch,Jinx,Meatball,Doc";
const char* const NICKS_OLD_M = "Pops,Gramps,Old Timer,Skip,Judge";
const char* const NICKS_OLD_F = "Nana,Granny,Duchess,Judge";
const char* const NICKS_TRAINED = "Sarge,Deadeye,Hawkeye,Ranger,Gunny,Bullseye,Major";

struct Tables {
    std::vector<std::string> first, family, nick;
    std::vector<unsigned char> firstCulture, familyCulture;
    std::vector<unsigned short> firstBy[C_COUNT][2][4], familyBy[C_COUNT];
    std::unordered_map<std::string, unsigned short> firstIdx, familyIdx, nickIdx;
    std::unordered_map<unsigned short, std::vector<unsigned short>> derived;   // first -> nicks
    std::vector<unsigned short> kid, any, oldM, oldF, trained;
};

template <class F> void Split(const char* s, char sep, F f) {
    std::string cur;
    for (const char* p = s;; ++p) {
        if (*p == sep || *p == 0) { if (!cur.empty()) f(cur); cur.clear(); if (*p == 0) break; }
        else cur += *p;
    }
}

unsigned short Intern(std::vector<std::string>& v, std::unordered_map<std::string, unsigned short>& idx, const std::string& s) {
    auto it = idx.find(s);
    if (it != idx.end()) return it->second;
    const unsigned short i = (unsigned short)v.size();
    v.push_back(s); idx.emplace(s, i);
    return i;
}

Tables Build() {
    Tables t;
    for (const FirstList& l : FIRST_LISTS)
        Split(l.Names, ' ', [&](const std::string& s) {
            const bool fresh = !t.firstIdx.count(s);
            const unsigned short i = Intern(t.first, t.firstIdx, s);
            if (fresh) t.firstCulture.push_back(l.Culture);
            t.firstBy[l.Culture][l.Female][l.Era].push_back(i);
        });
    for (const FamilyList& l : FAMILY_LISTS)
        Split(l.Names, ' ', [&](const std::string& s) {
            const bool fresh = !t.familyIdx.count(s);
            const unsigned short i = Intern(t.family, t.familyIdx, s);
            if (fresh) t.familyCulture.push_back(l.Culture);
            t.familyBy[l.Culture].push_back(i);
        });
    Split(DERIVED_NICKS, ';', [&](const std::string& entry) {
        const size_t colon = entry.find(':');
        if (colon == std::string::npos) return;
        auto it = t.firstIdx.find(entry.substr(0, colon));
        if (it == t.firstIdx.end()) return;
        Split(entry.c_str() + colon + 1, ',', [&](const std::string& n) { t.derived[it->second].push_back(Intern(t.nick, t.nickIdx, n)); });
    });
    auto pool = [&](const char* s, std::vector<unsigned short>& out) { Split(s, ',', [&](const std::string& n) { out.push_back(Intern(t.nick, t.nickIdx, n)); }); };
    pool(NICKS_KID, t.kid); pool(NICKS_ANY, t.any); pool(NICKS_OLD_M, t.oldM); pool(NICKS_OLD_F, t.oldF); pool(NICKS_TRAINED, t.trained);
    return t;
}

const Tables& T() { static const Tables t = Build(); return t; }

unsigned short Pick(const std::vector<unsigned short>& v, std::mt19937& rng) {
    return v.empty() ? PersonName::NONE : v[std::uniform_int_distribution<size_t>(0, v.size() - 1)(rng)];
}
double U(std::mt19937& rng) { return std::uniform_real_distribution<double>(0.0, 1.0)(rng); }

// First letter (a whole UTF-8 character) of s.
std::string Initial(const std::string& s) {
    if (s.empty()) return "";
    size_t n = 1;
    const unsigned char c = (unsigned char)s[0];
    if (c >= 0xF0) n = 4; else if (c >= 0xE0) n = 3; else if (c >= 0xC0) n = 2;
    return s.substr(0, n);
}
}

namespace SimNames {
int CultureCount() { return C_COUNT; }
const char* CultureName(int c) { return c >= 0 && c < C_COUNT ? CULTURE_NAMES[c] : "Unknown"; }

int PickCulture(std::mt19937& rng) {
    double u = U(rng);
    for (int c = 0; c < C_COUNT; ++c) { if (u < CULTURE_WEIGHTS[c]) return c; u -= CULTURE_WEIGHTS[c]; }
    return C_ENGLISH;
}

int CultureOfFamily(unsigned short f) { return f < T().familyCulture.size() ? T().familyCulture[f] : C_ENGLISH; }

unsigned short PickFamily(int culture, std::mt19937& rng) {
    if (culture < 0 || culture >= C_COUNT) culture = C_ENGLISH;
    return Pick(T().familyBy[culture], rng);
}

unsigned short PickFirst(int culture, bool female, int age, std::mt19937& rng) {
    if (culture < 0 || culture >= C_COUNT) culture = C_ENGLISH;
    if (culture != C_ENGLISH && age < 30 && U(rng) < IMMIGRANT_CHILD_ENGLISH_NAME) culture = C_ENGLISH;
    const auto& by = T().firstBy[culture][female ? 1 : 0];
    const int era = age >= 55 ? ERA_OLDER : age >= 30 ? ERA_MIDDLE : ERA_YOUNGER;
    if (!by[era].empty()) return Pick(by[era], rng);
    return Pick(by[ERA_ANY], rng);
}

unsigned short PickNick(const PersonName& n, bool female, int age, double skill, std::mt19937& rng) {
    const double rate = age < 13 ? 0.30 : age < 30 ? 0.35 : age < 65 ? 0.22 : 0.20;
    if (U(rng) >= rate) return PersonName::NONE;
    const Tables& t = T();
    if (skill >= 0.5 && U(rng) < 0.4) return Pick(t.trained, rng);
    auto d = t.derived.find(n.First);
    if (d != t.derived.end() && U(rng) < 0.55) return Pick(d->second, rng);
    if (age >= 13 && U(rng) < 0.25) {   // Initials, when they make a familiar nickname (AJ, TJ, Min-jun -> MJ)
        PersonName t2 = n; t2.Nick = NICK_INITIALS;
        static const char* const OK[] = { "AJ", "CJ", "DJ", "JJ", "JT", "KC", "MJ", "PJ", "TJ", "JD", "BJ", "RJ", "JC", "JR", "TK", "MC", "JB", "EJ", "DK", "SJ", "JH", "JW", "HJ" };
        const std::string s = NickText(t2);
        for (const char* ok : OK) if (s == ok) return NICK_INITIALS;
    }
    if (age < 13) return Pick(t.kid, rng);
    if (age >= 65 && U(rng) < 0.5) return Pick(female ? t.oldF : t.oldM, rng);
    return Pick(t.any, rng);
}

std::string FirstText(const PersonName& n) { return n.First < T().first.size() ? T().first[n.First] : std::string(); }

std::string FamilyBase(const PersonName& n) { return n.Family < T().family.size() ? T().family[n.Family] : std::string(); }

std::string FamilyText(const PersonName& n, bool female) {
    std::string s = FamilyBase(n);
    if (female && CultureOfFamily(n.Family) == C_RUSSIAN && s.size() > 2) {
        const std::string end = s.substr(s.size() - 2);
        if (end == "ov" || end == "ev" || end == "in") s += "a";   // Ivanov -> Ivanova
    }
    return s;
}

std::string NickText(const PersonName& n) {
    if (n.Nick == PersonName::NONE) return "";
    if (n.Nick == NICK_INITIALS) {
        const std::string f = FirstText(n);
        const size_t dash = f.find('-');
        if (dash != std::string::npos) return Initial(f) + Initial(f.substr(dash + 1));   // Min-jun -> MJ
        std::string s = Initial(f) + Initial(FamilyBase(n));
        for (char& c : s) if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        return s;
    }
    return n.Nick < T().nick.size() ? T().nick[n.Nick] : std::string();
}

std::string Full(const PersonName& n, bool female) {
    if (!n.Valid()) return "";
    std::string s = FirstText(n);
    const std::string nick = NickText(n);
    if (!nick.empty()) s += " \"" + nick + "\"";
    const std::string fam = FamilyText(n, female);
    if (!fam.empty()) s += " " + fam;
    return s;
}

std::string Short(const PersonName& n) {
    const std::string nick = NickText(n);
    return nick.empty() ? FirstText(n) : nick;
}

unsigned short FindFirst(const std::string& s) { auto it = T().firstIdx.find(s); return it == T().firstIdx.end() ? PersonName::NONE : it->second; }
unsigned short FindFamily(const std::string& s) { auto it = T().familyIdx.find(s); return it == T().familyIdx.end() ? PersonName::NONE : it->second; }
unsigned short FindNick(const std::string& s, const PersonName&) {
    if (s.empty()) return PersonName::NONE;
    if (s == "#initials") return NICK_INITIALS;
    auto it = T().nickIdx.find(s);
    return it == T().nickIdx.end() ? PersonName::NONE : it->second;
}
std::string NickSaved(const PersonName& n) { return n.Nick == NICK_INITIALS ? std::string("#initials") : NickText(n); }
}
