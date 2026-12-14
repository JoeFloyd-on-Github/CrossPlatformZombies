set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 6.7 REQUIRED COMPONENTS Gui Quick ShaderTools)
# QRhi headers are installed with the private headers on some Linux distributions (Debian/Ubuntu).
find_package(Qt6 6.7 QUIET COMPONENTS GuiPrivate)
qt_standard_project_setup(REQUIRES 6.7)
qt_policy(SET QTP0004 NEW)

qt_add_executable(CrossPlatformZombies
  main.cpp
  MapItem.cpp MapItem.h
  SimController.cpp SimController.h
  OverlayItem.cpp OverlayItem.h
  PhotoRenderer.cpp PhotoRenderer.h
  ViewMath.h SnapshotTimeline.h
)

qt_add_qml_module(CrossPlatformZombies
  URI Zombies
  VERSION 1.0
  QML_FILES qml/Main.qml qml/SidePanel.qml qml/NewWorldDialog.qml qml/Compass.qml qml/HeadingTape.qml qml/NavPad.qml qml/TuningDialog.qml
)

qt_add_shaders(CrossPlatformZombies "shaders"
  PREFIX "/shaders"
  GLSL "300es,330"   # texelFetch etc.: needs OpenGL 3.3 / ES 3.0 (Vulkan, Metal, D3D are unaffected)
  BASE ${PROJECT_SOURCE_DIR}/shaders
  FILES
    ${PROJECT_SOURCE_DIR}/shaders/terrain.vert
    ${PROJECT_SOURCE_DIR}/shaders/terrain.frag
    ${PROJECT_SOURCE_DIR}/shaders/mesh.vert
    ${PROJECT_SOURCE_DIR}/shaders/mesh.frag
    ${PROJECT_SOURCE_DIR}/shaders/agent.vert
    ${PROJECT_SOURCE_DIR}/shaders/agent.frag
    ${PROJECT_SOURCE_DIR}/shaders/item.vert
    ${PROJECT_SOURCE_DIR}/shaders/item.frag
    ${PROJECT_SOURCE_DIR}/shaders/avatar.vert
    ${PROJECT_SOURCE_DIR}/shaders/avatar.frag
    ${PROJECT_SOURCE_DIR}/shaders/sky.vert
    ${PROJECT_SOURCE_DIR}/shaders/sky.frag
    ${PROJECT_SOURCE_DIR}/shaders/photo_terrain.vert
    ${PROJECT_SOURCE_DIR}/shaders/photo_terrain.frag
    ${PROJECT_SOURCE_DIR}/shaders/photo_mesh.vert
    ${PROJECT_SOURCE_DIR}/shaders/photo_mesh.frag
    ${PROJECT_SOURCE_DIR}/shaders/photo_water.frag
    ${PROJECT_SOURCE_DIR}/shaders/tree.vert
    ${PROJECT_SOURCE_DIR}/shaders/tree.frag
    ${PROJECT_SOURCE_DIR}/shaders/photo_shadow.vert
    ${PROJECT_SOURCE_DIR}/shaders/photo_shadow.frag
    ${PROJECT_SOURCE_DIR}/shaders/tree_shadow.vert
    ${PROJECT_SOURCE_DIR}/shaders/photo_far.vert
    ${PROJECT_SOURCE_DIR}/shaders/photo_far.frag
)

target_link_libraries(CrossPlatformZombies PRIVATE Qt6::Gui Qt6::GuiPrivate Qt6::Quick simcore gisdata render)
set_target_properties(CrossPlatformZombies PROPERTIES WIN32_EXECUTABLE ON MACOSX_BUNDLE ON)

# Windows: copy the Qt DLLs, plugins and QML modules beside the program after each build, so it runs from the
# build folder and the folder can be zipped and handed out (GDAL's DLLs are copied by vcpkg's toolchain).
option(CPZ_WINDEPLOYQT "Windows: run windeployqt after building the app" ON)
if(WIN32 AND CPZ_WINDEPLOYQT)
  if(TARGET Qt6::windeployqt)
    set(_windeployqt "$<TARGET_FILE:Qt6::windeployqt>")
  else()
    find_program(CPZ_WINDEPLOYQT_EXE windeployqt HINTS "${QT6_INSTALL_PREFIX}/bin" REQUIRED)
    set(_windeployqt "${CPZ_WINDEPLOYQT_EXE}")
  endif()
  add_custom_command(TARGET CrossPlatformZombies POST_BUILD
    COMMAND "${_windeployqt}" --no-translations --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml" "$<TARGET_FILE:CrossPlatformZombies>"
    COMMENT "windeployqt: Qt runtime beside CrossPlatformZombies.exe"
    VERBATIM)
endif()
