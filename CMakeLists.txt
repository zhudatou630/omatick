cmake_minimum_required(VERSION 3.21)
project(omatick LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 Test)
include(cmake/LongbridgeSDK.cmake)
include(GNUInstallDirs)

set(CMAKE_BUILD_RPATH "${LONGBRIDGE_SDK_ROOT}/lib")
set(CMAKE_INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}/omatick")

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omatick_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omatick_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omatick_core STATIC ${omatick_sources})
target_include_directories(omatick_core PUBLIC src)
target_link_libraries(omatick_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2
  Longbridge::cpp)
target_compile_options(omatick_core PUBLIC -Wall -Wextra)

add_executable(omatick src/main.cpp src/resources.qrc)
target_link_libraries(omatick PRIVATE omatick_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(omatick_tests tests/omatick_tests.cpp src/resources.qrc)
target_link_libraries(omatick_tests PRIVATE omatick_core Qt6::Test)
add_test(NAME omatick_tests COMMAND omatick_tests)
set_tests_properties(omatick_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
# The scale is one for the whole process, so the fractional one gets its own.
add_test(NAME omatick_tests_scaled COMMAND omatick_tests windowChartIsSharp dualChartPanesAreSharp)
set_tests_properties(omatick_tests_scaled PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.6")

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
install(TARGETS omatick RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS ${LONGBRIDGE_SDK_LIBRARIES} DESTINATION ${CMAKE_INSTALL_LIBDIR}/omatick)
install(FILES share/omatick.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omatick.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omatick)
