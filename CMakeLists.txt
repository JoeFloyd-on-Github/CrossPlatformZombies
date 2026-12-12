cmake_minimum_required(VERSION 3.25)
project(CrossPlatformZombies VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(CPZ_BUILD_APP "Build the Qt application (needs Qt 6.7+)" ON)

if(MSVC)
  # Sources are UTF-8 (°C, © in strings); conformance mode like GCC/Clang; big translation units.
  # C4244/C4267/C4305 (implicit narrowing double->float, size_t->int) are off, as GCC's -Wall doesn't flag them either.
  add_compile_options(/utf-8 /bigobj $<$<COMPILE_LANGUAGE:CXX>:/permissive-> /wd4244 /wd4267 /wd4305)
endif()
if(WIN32)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  # All programs in one folder, so the GDAL/Qt DLLs and GIS data files copied beside them serve every one.
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endif()

add_subdirectory(src/simcore)
add_subdirectory(src/gisdata)
add_subdirectory(src/render)
add_subdirectory(src/avatars)
add_subdirectory(src/cli)
enable_testing()
add_subdirectory(tests)
if(CPZ_BUILD_APP)
  add_subdirectory(src/app)
endif()
