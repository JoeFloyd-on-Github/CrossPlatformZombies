# Qt-free simulation library ported from MFCApplication_Zombies.
file(GLOB SIMCORE_SOURCES CONFIGURE_DEPENDS *.cpp *.h)
add_library(simcore STATIC ${SIMCORE_SOURCES})
target_include_directories(simcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
find_package(Threads REQUIRED)
target_link_libraries(simcore PUBLIC Threads::Threads)
if(MSVC)
  target_compile_options(simcore PRIVATE /W3)   # /utf-8, /permissive-, NOMINMAX...: top-level CMakeLists.txt
else()
  target_compile_options(simcore PRIVATE -Wall -Wno-unused-variable -Wno-unused-but-set-variable -Wno-sign-compare -Wno-misleading-indentation -Wno-reorder)
endif()
