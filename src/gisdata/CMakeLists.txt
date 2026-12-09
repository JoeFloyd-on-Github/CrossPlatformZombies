# Region packs (GeoPackage + GeoTIFF) and the GIS data fetchers. Depends on GDAL, not on Qt.
find_package(GDAL CONFIG QUIET)
if(NOT GDAL_FOUND)
  find_package(GDAL REQUIRED)   # CMake's FindGDAL module
endif()
add_library(gisdata STATIC RegionPack.cpp RegionPack.h RegionFetch.cpp RegionFetch.h AvatarFetch.cpp AvatarFetch.h)
target_include_directories(gisdata PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
find_package(ZLIB REQUIRED)
target_link_libraries(gisdata PUBLIC simcore render GDAL::GDAL ZLIB::ZLIB)
