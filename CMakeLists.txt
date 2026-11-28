cmake_minimum_required(VERSION 3.21)
project(IncusQt VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(GNUInstallDirs)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Svg)
find_package(PkgConfig REQUIRED)
pkg_check_modules(VTERM REQUIRED IMPORTED_TARGET vterm)
pkg_check_modules(YAMLCPP REQUIRED IMPORTED_TARGET yaml-cpp)
pkg_check_modules(SPICE REQUIRED IMPORTED_TARGET spice-client-glib-2.0)

file(GLOB SOURCES CONFIGURE_DEPENDS src/*.cpp src/core/*.cpp src/core/*.h src/ui/*.cpp src/ui/*.h)
add_executable(incusqt ${SOURCES})
target_include_directories(incusqt PRIVATE src)
set(INCUSQT_FONT_DIR "$ENV{INCUSQT_FONT_DIR}" CACHE PATH "Directory holding InterVariable.ttf (optional)")
target_compile_definitions(incusqt PRIVATE
  QT_NO_KEYWORDS
  INCUSQT_FONT_DIR="${INCUSQT_FONT_DIR}"
  INCUSQT_VERSION="${PROJECT_VERSION}"
  INCUSQT_LIBEXEC="${CMAKE_INSTALL_FULL_LIBEXECDIR}")
target_compile_options(incusqt PRIVATE -Wall -Wextra -Wno-deprecated-declarations -Wno-missing-field-initializers)
target_link_libraries(incusqt PRIVATE Qt6::Widgets Qt6::Network Qt6::Svg
  PkgConfig::VTERM PkgConfig::YAMLCPP PkgConfig::SPICE)

# Tiny root helper, started through pkexec, that hands the GUI file
# descriptors connected to the privileged Incus socket.
add_executable(incusqt-admin-helper src/helper/admin_helper.cpp)
target_compile_options(incusqt-admin-helper PRIVATE -Wall -Wextra)

configure_file(data/org.incusqt.admin.policy.in org.incusqt.admin.policy @ONLY)
install(TARGETS incusqt RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS incusqt-admin-helper RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR})
install(FILES ${CMAKE_BINARY_DIR}/org.incusqt.admin.policy
  DESTINATION ${CMAKE_INSTALL_DATADIR}/polkit-1/actions)
install(FILES data/incusqt.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/incusqt.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
