#pragma once
#include <random>
#include <string>
#include <memory>
#include "SimFeatureSource.h"

// Current weather, as seen by the simulation and the UI.
struct WeatherState {
    int Year = 2026, Month = 1, Day = 1;   // Calendar date of the current sim day
    int DayOfYear = 1;                     // 1..365/366
    double TempC = 10.0;                   // Air temperature now
    double TodayHighC = 15.0, TodayLowC = 5.0;
    bool Raining = false;
    double RainRateMMPerHour = 0.0;        // While raining
    double TodayRainMM = 0.0;              // Total rain scheduled for today
    double Wetness = 0.0;                  // 0..1 ground/body wetness from recent rain (decays over ~2 days)
    std::string Station;                   // Climate station the normals come from
};

// Stochastic daily weather driven by monthly climate normals for the station nearest the map centre.
// Temperatures follow the seasonal normals plus a persistent day-to-day anomaly; rain follows a
// wet/dry-day Markov chain whose monthly totals match the normals.
class SimWeather
{
public:
    // startYear/Month/Day is sim day 0. Picks the nearest station to (lat, lon).
    void Initialize(double lat, double lon, int startYear, int startMonth, int startDay, unsigned seed);
    // Climate normals to use instead of the built-in station table (null = nearest built-in station).
    // Takes effect at the next Initialize.
    void SetStationNormals(const SimClimateNormals* normals);

    // Advances to the given sim time (whole days elapsed since the start date + hour of day).
    // dtSeconds is the step length, used for the wetness decay and rain accumulation.
    void Advance(double totalSimDays, double timeOfDayHours, double dtSeconds);

    const WeatherState& Current() const { return m_State; }
    // The normal high and low for sim day dayIndex (seasonal normals, no anomaly), for histories before the run.
    void NormalsFor(long long dayIndex, double& highC, double& lowC) const;
    static double WetDayFraction();   // Share of days with rain (the wet/dry chain's long-run mean)

    struct Station;   // Climate normals for one weather station (table in SimWeather.cpp)

private:
    void GenerateDay(long long dayIndex);
    void ClimateFor(int dayOfYear, int year, double& highC, double& lowC, double& precipMMPerMonth, int& daysInMonth) const;
    void UpdateCalendar(long long dayIndex);

    const Station* m_pStation = nullptr;
    std::shared_ptr<Station> m_Custom;   // From SetStationNormals
    std::string m_CustomName;
    int m_StartYear = 2026, m_StartMonth = 1, m_StartDay = 1;
    long long m_DayIndex = -1;            // Sim day the daily values were generated for
    double m_TempAnomalyC = 0.0;          // AR(1) anomaly carried between days
    bool m_PrevDayWet = false;
    double m_RainStartHour = 0.0, m_RainHours = 0.0;
    std::mt19937 m_Rng;
    WeatherState m_State;
};
