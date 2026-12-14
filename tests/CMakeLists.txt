add_executable(world_cache_test world_cache_test.cpp)
target_link_libraries(world_cache_test PRIVATE simcore gisdata)

# Needs a region pack: cmake -DCPZ_TEST_PACK=/path/to/pack, then ctest.
set(CPZ_TEST_PACK "" CACHE PATH "Region pack used by data-dependent tests")
if(CPZ_TEST_PACK)
  add_test(NAME world_cache COMMAND world_cache_test ${CPZ_TEST_PACK})
endif()

add_executable(homes_test homes_test.cpp)
target_link_libraries(homes_test PRIVATE simcore gisdata)
if(CPZ_TEST_PACK)
  add_test(NAME homes COMMAND homes_test ${CPZ_TEST_PACK})
endif()

add_executable(sight_test sight_test.cpp)
target_link_libraries(sight_test PRIVATE simcore gisdata)
if(CPZ_TEST_PACK)
  add_test(NAME sight COMMAND sight_test ${CPZ_TEST_PACK})
endif()

add_executable(wallfollow_test wallfollow_test.cpp)
target_link_libraries(wallfollow_test PRIVATE simcore gisdata)
if(CPZ_TEST_PACK)
  add_test(NAME wallfollow COMMAND wallfollow_test ${CPZ_TEST_PACK})
endif()

add_executable(items_test items_test.cpp)
target_link_libraries(items_test PRIVATE simcore gisdata)
if(CPZ_TEST_PACK)
  add_test(NAME items COMMAND items_test ${CPZ_TEST_PACK})
endif()

add_executable(structures_test structures_test.cpp)
target_link_libraries(structures_test PRIVATE simcore gisdata)
if(CPZ_TEST_PACK)
  add_test(NAME structures COMMAND structures_test ${CPZ_TEST_PACK})
endif()

# Spatial grids against brute force (no data needed).
add_executable(grid_test grid_test.cpp)
target_link_libraries(grid_test PRIVATE simcore)
add_test(NAME grids COMMAND grid_test)

# Spatial index benchmark (grids vs k-d tree vs quadtree on simulation-shaped data); not a ctest.
add_executable(spatial_bench spatial_bench.cpp)
target_link_libraries(spatial_bench PRIVATE simcore)

# Avatar posing (needs an avatar pack: zsim import-avatars, then cmake -DCPZ_AVATAR_PACK=data/avatars/avatars.bin).
add_executable(avatar_test avatar_test.cpp)
target_link_libraries(avatar_test PRIVATE render)
set(CPZ_AVATAR_PACK "" CACHE FILEPATH "Avatar pack used by avatar_test")
if(CPZ_AVATAR_PACK)
  add_test(NAME avatars COMMAND avatar_test ${CPZ_AVATAR_PACK})
endif()

# Every death rises (UseDeadRise): corpses rise, bodies dealt with, risen indoors and out of the door.
add_executable(dead_test dead_test.cpp)
target_link_libraries(dead_test PRIVATE simcore gisdata)
if(CPZ_TEST_PACK)
  add_test(NAME dead COMMAND dead_test ${CPZ_TEST_PACK})
endif()

add_executable(standing_test standing_test.cpp)
target_link_libraries(standing_test PRIVATE simcore gisdata)
if(CPZ_TEST_PACK)
  add_test(NAME standing COMMAND standing_test ${CPZ_TEST_PACK})
endif()
