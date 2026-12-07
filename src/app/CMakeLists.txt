find_package(Qt6 6.7 REQUIRED COMPONENTS Gui Quick ShaderTools)
# QRhi headers are installed with the private headers on some Linux distributions (Debian/Ubuntu).
find_package(Qt6 6.7 QUIET COMPONENTS GuiPrivate)
qt_standard_project_setup(REQUIRES 6.7)
qt_policy(SET QTP0004 NEW)

qt_add_executable(CrossPlatformZombies
  main.cpp
  MapItem.cpp MapItem.h
)

qt_add_qml_module(CrossPlatformZombies
  URI Zombies
  VERSION 1.0
  QML_FILES qml/Main.qml
)

qt_add_shaders(CrossPlatformZombies "shaders"
  PREFIX "/shaders"
  BASE ${PROJECT_SOURCE_DIR}/shaders
  FILES
    ${PROJECT_SOURCE_DIR}/shaders/color.vert
    ${PROJECT_SOURCE_DIR}/shaders/color.frag
)

target_link_libraries(CrossPlatformZombies PRIVATE Qt6::Gui Qt6::GuiPrivate Qt6::Quick simcore)
set_target_properties(CrossPlatformZombies PROPERTIES WIN32_EXECUTABLE ON MACOSX_BUNDLE ON)
