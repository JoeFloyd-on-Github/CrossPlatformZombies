# Qt-free geometry building for the GPU renderer (meshes, textures, height lookup).
add_library(render STATIC WorldMeshes.cpp WorldMeshes.h ItemModels.cpp ItemModels.h AvatarPack.cpp AvatarPack.h Avatars.cpp Avatars.h
  PhotoTextures.cpp PhotoTextures.h PhotoWorld.cpp PhotoWorld.h)
target_include_directories(render PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE ${PROJECT_SOURCE_DIR}/third_party/earcut)
target_link_libraries(render PUBLIC simcore)
