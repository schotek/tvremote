cmake_minimum_required(VERSION 3.21)
project(tvremote VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
# The certificate this computer shows a TV is made with OpenSSL, which Qt's
# own TLS already brings along.
find_package(OpenSSL REQUIRED)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB tvremote_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM tvremote_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(tvremote_core STATIC ${tvremote_sources})
target_include_directories(tvremote_core PUBLIC src)
target_link_libraries(tvremote_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus OpenSSL::Crypto)
target_compile_definitions(tvremote_core PUBLIC TVREMOTE_VERSION="${PROJECT_VERSION}")
target_compile_options(tvremote_core PUBLIC -Wall -Wextra)

add_executable(tvremote src/main.cpp src/resources.qrc)
target_link_libraries(tvremote PRIVATE tvremote_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(tvremote_tests tests/tvremote_tests.cpp tests/faketv.h src/resources.qrc)
# One test drives the command line, so the app is built before the tests run.
add_dependencies(tvremote_tests tvremote)
target_link_libraries(tvremote_tests PRIVATE tvremote_core Qt6::Test)
add_test(NAME tvremote_tests COMMAND tvremote_tests)
set_tests_properties(tvremote_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS tvremote RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/tvremote.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/tvremote.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
# The Omarchy bar widget, which tvremote-omarchy links into a user's shell.
install(DIRECTORY plugin/schotek.tvremote DESTINATION ${CMAKE_INSTALL_DATADIR}/tvremote)
install(PROGRAMS bin/tvremote-omarchy DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/tvremote)
