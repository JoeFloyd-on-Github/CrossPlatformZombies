#include "SimWeather.h"
#include <cmath>
#include <ctime>

namespace {
    const double kPi = 3.14159265358979323846;
    double FToC(double f) { return (f - 32.0) * 5.0 / 9.0; }
    bool IsLeap(int y) { return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0); }
    const int kDaysInMonth[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int DaysIn(int month1, int year) { return (month1 == 2 && IsLeap(year)) ? 29 : kDaysInMonth[month1 - 1]; }

    // Wet-day statistics for the region (~10 days/month with >= 0.01" of rain).
    const double kWetDayFraction = 0.32;      // Long-run fraction of wet days
    const double kWetAfterWet = 0.50;         // Persistence: P(wet | yesterday wet)
    const double kWetAfterDry = kWetDayFraction * (1.0 - kWetAfterWet) / (1.0 - kWetDayFraction);
    const double kTypicalRainRateMMPerHour = 2.5;
    const double kTempAnomalyPersistence = 0.6; // AR(1) day-to-day correlation
    const double kTempAnomalyStdDevC = 2.8;     // Long-run spread of daily departures (~5 F)
    const double kWetnessTimeConstantDays = 2.0;
    const double kWetnessSaturationMM = 10.0;   // Rain that fully soaks things
}

// Monthly climate normals (Jan..Dec): mean daily max/min temperature (F) and precipitation (inches).
// Temperatures: NOAA monthly normals as tabulated by climate-charts.com for each station.
// Dulles precipitation: NWS Sterling (LWX) 1991-2020 normals (preliminary); Reagan precipitation:
// climate-charts.com. Edit or extend this table to add stations; the nearest one to the map is used.
struct SimWeather::Station {
    const char* Name;
    double Lat, Lon;
    double HighF[12], LowF[12], PrecipIn[12];
};

static const SimWeather::Station* NearestStation(double lat, double lon);

static const struct StationTable { SimWeather::Station s[2]; } kStations = { {
    { "Washington Dulles (IAD)", 38.9408, -77.4636,
      { 43.3, 46.1, 55.7, 67.1, 75.8, 84.0, 88.6, 86.5, 79.8, 68.6, 56.4, 47.6 },
      { 25.4, 26.7, 34.1, 43.7, 54.2, 62.7, 67.3, 65.7, 58.8, 46.8, 35.6, 30.3 },
      { 2.94, 2.61, 3.50, 3.47, 4.72, 4.30, 4.15, 3.53, 3.94, 3.65, 3.13, 3.30 } },
    { "Reagan National (DCA)", 38.8483, -77.0342,
      { 45.6, 48.0, 57.6, 68.3, 76.6, 85.7, 90.2, 87.2, 81.3, 70.0, 57.8, 49.5 },
      { 30.2, 31.6, 38.9, 48.9, 58.8, 68.2, 73.1, 71.4, 65.0, 53.2, 41.6, 35.2 },
      { 2.5, 2.6, 2.7, 3.5, 4.5, 5.0, 4.7, 3.5, 4.0, 4.1, 2.9, 3.7 } },
} };

static const SimWeather::Station* NearestStation(double lat, double lon) {
    const SimWeather::Station* best = nullptr;
    double bestD = 1e300;
    for (const auto& st : kStations.s) {
        double dLat = (st.Lat - lat) * kPi / 180.0, dLon = (st.Lon - lon) * kPi / 180.0;
        double a = std::sin(dLat / 2) * std::sin(dLat / 2) +
            std::cos(lat * kPi / 180.0) * std::cos(st.Lat * kPi / 180.0) * std::sin(dLon / 2) * std::sin(dLon / 2);
        double d = 2.0 * std::atan2(std::sqrt(a), std::sqrt(1.0 - a));
        if (d < bestD) { bestD = d; best = &st; }
    }
    return best;
}

void SimWeather::SetStationNormals(const SimClimateNormals* n) {
    if (!n) { m_Custom.reset(); return; }
    m_CustomName = n->Station + " (NOAA 1991-2020 normals)";
    m_Custom = std::make_shared<Station>();
    m_Custom->Name = m_CustomName.c_str();
    m_Custom->Lat = n->Lat; m_Custom->Lon = n->Lon;
    for (int m = 0; m < 12; ++m) { m_Custom->HighF[m] = n->HighF[m]; m_Custom->LowF[m] = n->LowF[m]; m_Custom->PrecipIn[m] = n->PrecipIn[m]; }
}

void SimWeather::Initialize(double lat, double lon, int startYear, int startMonth, int startDay, unsigned seed) {
    m_pStation = m_Custom ? m_Custom.get() : NearestStation(lat, lon);
    m_StartYear = startYear; m_StartMonth = (startMonth >= 1 && startMonth <= 12) ? startMonth : 1;
    m_StartDay = (startDay >= 1 && startDay <= 31) ? startDay : 1;
    m_Rng.seed(seed);
    m_DayIndex = -1;
    m_TempAnomalyC = std::normal_distribution<double>(0.0, kTempAnomalyStdDevC)(m_Rng);
    m_PrevDayWet = std::uniform_real_distribution<double>(0.0, 1.0)(m_Rng) < kWetDayFraction;
    m_State = WeatherState();
    m_State.Station = m_pStation ? m_pStation->Name : "";
    Advance(0.0, 12.0, 0.0);
}

// Converts sim day index to a calendar date (noon avoids DST edge cases in mktime).
void SimWeather::UpdateCalendar(long long dayIndex) {
    std::tm t = {};
    t.tm_year = m_StartYear - 1900; t.tm_mon = m_StartMonth - 1; t.tm_mday = m_StartDay + (int)dayIndex;
    t.tm_hour = 12; t.tm_isdst = -1;
    std::mktime(&t);
    m_State.Year = t.tm_year + 1900; m_State.Month = t.tm_mon + 1; m_State.Day = t.tm_mday;
    m_State.DayOfYear = t.tm_yday + 1;
}

// Seasonal normals for a day of the year: monthly values sit mid-month and are interpolated between.
void SimWeather::ClimateFor(int dayOfYear, int year, double& highC, double& lowC, double& precipMMPerMonth, int& daysInMonth) const {
    const double yearDays = IsLeap(year) ? 366.0 : 365.0;
    double monthPos = (dayOfYear - 0.5) / yearDays * 12.0 - 0.5;   // 0 = mid-January
    int m0 = (int)std::floor(monthPos);
    double f = monthPos - m0;
    int a = ((m0 % 12) + 12) % 12, b = (a + 1) % 12;
    const Station& s = *m_pStation;
    highC = FToC(s.HighF[a] + (s.HighF[b] - s.HighF[a]) * f);
    lowC = FToC(s.LowF[a] + (s.LowF[b] - s.LowF[a]) * f);
    precipMMPerMonth = (s.PrecipIn[a] + (s.PrecipIn[b] - s.PrecipIn[a]) * f) * 25.4;
    daysInMonth = DaysIn(m_State.Month, year);
}

void SimWeather::NormalsFor(long long dayIndex, double& highC, double& lowC) const {
    highC = 15.0; lowC = 5.0;
    if (!m_pStation) return;
    std::tm t = {};
    t.tm_year = m_StartYear - 1900; t.tm_mon = m_StartMonth - 1; t.tm_mday = m_StartDay + (int)dayIndex;
    t.tm_hour = 12; t.tm_isdst = -1;
    std::mktime(&t);
    double precip; int days;
    ClimateFor(t.tm_yday + 1, t.tm_year + 1900, highC, lowC, precip, days);
}

double SimWeather::WetDayFraction() { return kWetDayFraction; }

void SimWeather::GenerateDay(long long dayIndex) {
    UpdateCalendar(dayIndex);
    double highC, lowC, precipMM; int daysInMonth;
    ClimateFor(m_State.DayOfYear, m_State.Year, highC, lowC, precipMM, daysInMonth);

    // Temperature: normals plus a persistent anomaly (warm/cold spells last a few days).
    std::normal_distribution<double> innov(0.0, kTempAnomalyStdDevC * std::sqrt(1.0 - kTempAnomalyPersistence * kTempAnomalyPersistence));
    m_TempAnomalyC = kTempAnomalyPersistence * m_TempAnomalyC + innov(m_Rng);
    m_State.TodayHighC = highC + m_TempAnomalyC;
    m_State.TodayLowC = lowC + 0.8 * m_TempAnomalyC;

    // Rain: wet/dry chain; wet-day totals are exponential with the month's mean per wet day.
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    bool wet = unit(m_Rng) < (m_PrevDayWet ? kWetAfterWet : kWetAfterDry);
    m_PrevDayWet = wet;
    m_State.TodayRainMM = 0.0; m_RainHours = 0.0; m_RainStartHour = 0.0;
    if (wet) {
        double meanPerWetDay = precipMM / (kWetDayFraction * daysInMonth);
        m_State.TodayRainMM = std::exponential_distribution<double>(1.0 / meanPerWetDay)(m_Rng);
        m_RainHours = (std::min)(12.0, (std::max)(1.0, m_State.TodayRainMM / kTypicalRainRateMMPerHour));
        m_RainStartHour = unit(m_Rng) * (24.0 - m_RainHours);
    }
    m_DayIndex = dayIndex;
}

void SimWeather::Advance(double totalSimDays, double timeOfDayHours, double dtSeconds) {
    if (!m_pStation) return;
    long long day = (long long)std::floor(totalSimDays + 1e-9);
    while (m_DayIndex < day) GenerateDay(m_DayIndex < 0 ? day : m_DayIndex + 1);

    // Diurnal curve: minimum near 06:00, maximum near 15:00.
    double h = timeOfDayHours, shape;
    if (h >= 6.0 && h <= 15.0) shape = 0.5 - 0.5 * std::cos(kPi * (h - 6.0) / 9.0);
    else { double hh = (h < 6.0) ? h + 24.0 : h; shape = 0.5 + 0.5 * std::cos(kPi * (hh - 15.0) / 15.0); }
    m_State.TempC = m_State.TodayLowC + (m_State.TodayHighC - m_State.TodayLowC) * shape;

    m_State.Raining = m_RainHours > 0.0 && h >= m_RainStartHour && h < m_RainStartHour + m_RainHours;
    m_State.RainRateMMPerHour = m_State.Raining ? m_State.TodayRainMM / m_RainHours : 0.0;

    // Wetness: soaks up with rain, dries out exponentially.
    if (dtSeconds > 0.0) {
        double dtDays = dtSeconds / 86400.0;
        double rainMM = m_State.RainRateMMPerHour * dtSeconds / 3600.0;
        m_State.Wetness = m_State.Wetness * std::exp(-dtDays / kWetnessTimeConstantDays) + rainMM / kWetnessSaturationMM;
        if (m_State.Wetness > 1.0) m_State.Wetness = 1.0;
    }
}
