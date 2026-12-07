#pragma once
#include "SimTypes.h"
#include "SimFeatureSource.h"
#include <vector>
#include <string>

class SimWorldLoader
{
public:
    // Main Loading Interface
    // Rasterizes land cover into `grid` (if given) and builds spline shapes for rendering into `shapes` (if given).
    static void LoadEnvironment(SimFeatureSource& source, const SimParams& params, std::vector<GridNode>* grid, std::vector<SimLandCover>* shapes);
    static void LoadRoads(SimFeatureSource& source, const SimParams& params, std::vector<SimRoad>& roads, std::vector<GridNode>& grid);
    static void LoadBuildings(SimFeatureSource& source, const SimParams& params, std::vector<SimBuilding>& buildings, std::vector<GridNode>& grid);

    // Optional region-pack layers (visit nothing for CSV sources). Census blocks keep only outer rings.
    static void LoadCensusBlocks(SimFeatureSource& source, const SimParams& params, std::vector<SimCensusBlock>& blocks);
    static void LoadPois(SimFeatureSource& source, const SimParams& params, std::vector<SimPoi>& pois);
    // POI kind from OSM tags (amenity, shop, healthcare); POI_NONE if not survival-relevant.
    static int PoiKindFor(const std::string& amenity, const std::string& shop, const std::string& healthcare);

    // Helpers exposed if needed (or kept private to cpp if strictly internal)
    static SimPoint GeoToMeters(double lat, double lon, const SimParams& params);

    static std::vector<std::string> ParseCSVLine(const std::string& line);

private:
    static std::vector<SimPolygon> ParseWKT_MultiPolygon(const std::string& wkt, const SimParams& params);
    // Like ParseWKT_MultiPolygon but keeps each polygon's rings together: result[i][0] is polygon i's outer ring,
    // result[i][1..] are its holes.
    static std::vector<std::vector<SimPolygon>> ParseWKT_PolygonsWithHoles(const std::string& wkt, const SimParams& params);
    static SimLandCover BuildSplineShape(const std::vector<SimPolygon>& rings, TerrainType type);

    // Grid Generation Helpers
    //static void PaintRoadLine(double x1, double y1, double x2, double y2, const SimParams& params, std::vector<GridNode>& grid);
    static void PaintRoadLine(double x1, double y1, double x2, double y2, const SimParams& params, std::vector<GridNode>& grid, int gridSizeInt, double cellSize);
    static void FillGridPolygon(const std::vector<SimPolygon>& rings, TerrainType type, double vegetationDensity, const SimParams& params, std::vector<GridNode>& grid);
    static void ComputeFootprint(const SimPolygon& poly, double& cx, double& cy, double& area);
    static void ClassifyBuilding(const std::string& building, const std::string& amenity, const std::string& name, SimBuilding& b);
    static void RasterizeBuilding(const SimPolygon& poly, BuildingType bType, const SimParams& params, int buildingIndex, std::vector<GridNode>& grid);
    static bool IsPointInPolygon(const SimPoint& p, const SimPolygon& poly);
};
