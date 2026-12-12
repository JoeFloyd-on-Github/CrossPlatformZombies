# Region packs (GeoPackage + GeoTIFF) and the GIS data fetchers. Depends on GDAL, not on Qt.
find_package(GDAL CONFIG QUIET)
if(NOT GDAL_FOUND)
  find_package(GDAL REQUIRED)   # CMake's FindGDAL module
endif()
add_library(gisdata STATIC RegionPack.cpp RegionPack.h RegionFetch.cpp RegionFetch.h AvatarFetch.cpp AvatarFetch.h
  Platform.cpp Platform.h)
target_include_directories(gisdata PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
find_package(ZLIB REQUIRED)
target_link_libraries(gisdata PUBLIC simcore render GDAL::GDAL ZLIB::ZLIB)

# Windows: GDAL's and PROJ's run-time data files beside the programs (EnsureGdalRegistered looks there). The
# defaults are vcpkg's install folders; with another GDAL (OSGeo4W, conda) point these at its share/gdal and share/proj.
if(WIN32)
  set(_vcpkg_share "")
  if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    set(_vcpkg_share "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
  endif()
  set(CPZ_GDAL_DATA "${_vcpkg_share}/gdal" CACHE PATH "GDAL data folder (holds osmconf.ini) copied beside the programs")
  set(CPZ_PROJ_DATA "${_vcpkg_share}/proj" CACHE PATH "PROJ data folder (holds proj.db) copied beside the programs")
  if(EXISTS "${CPZ_GDAL_DATA}/osmconf.ini" AND EXISTS "${CPZ_PROJ_DATA}/proj.db")
    set(_out "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
    add_custom_command(
      OUTPUT "${_out}/gdal-data/osmconf.ini" "${_out}/proj-data/proj.db"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${CPZ_GDAL_DATA}" "${_out}/gdal-data"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${CPZ_PROJ_DATA}" "${_out}/proj-data"
      DEPENDS "${CPZ_GDAL_DATA}/osmconf.ini" "${CPZ_PROJ_DATA}/proj.db"
      COMMENT "Copying GDAL and PROJ data beside the programs")
    add_custom_target(gis_runtime_data ALL DEPENDS "${_out}/gdal-data/osmconf.ini" "${_out}/proj-data/proj.db")
  else()
    message(WARNING "GDAL/PROJ data not found (CPZ_GDAL_DATA=${CPZ_GDAL_DATA}, CPZ_PROJ_DATA=${CPZ_PROJ_DATA}): "
                    "zsim fetch will need GDAL_DATA and PROJ_DATA set in the environment.")
  endif()
endif()
