# Importer for the Rocketbox avatar library (FBX via ufbx, TGA) -> render::AvatarPack. Used by zsim import-avatars.
add_library(ufbx STATIC ${PROJECT_SOURCE_DIR}/third_party/ufbx/ufbx.c)
target_include_directories(ufbx PUBLIC ${PROJECT_SOURCE_DIR}/third_party/ufbx)
set_target_properties(ufbx PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)

add_library(avatarimport STATIC AvatarImport.cpp AvatarImport.h)
target_include_directories(avatarimport PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(avatarimport PUBLIC render PRIVATE ufbx)
