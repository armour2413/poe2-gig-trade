cmake_minimum_required(VERSION 3.21)
project(poe2-gig-trade VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network DBus Qml Quick)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
pkg_check_modules(TESSERACT REQUIRED IMPORTED_TARGET tesseract)
pkg_check_modules(XLIBS REQUIRED IMPORTED_TARGET x11 xtst xi)

add_library(core STATIC
  src/app.cpp src/app.h src/capture.cpp src/capture.h src/gamelink.cpp src/gamelink.h
  src/corruption.cpp src/corruption.h src/gamefont.cpp src/gamefont.h src/item.cpp src/item.h src/modinfo.cpp src/modinfo.h src/net.cpp src/net.h src/query.cpp src/query.h src/runepanel.cpp src/runepanel.h src/savedstrings.cpp src/savedstrings.h src/trend.cpp src/trend.h)
target_include_directories(core PUBLIC src)
target_compile_options(core PRIVATE -Wall -Wextra)
target_link_libraries(core PUBLIC Qt6::Gui Qt6::Network Qt6::DBus Qt6::Quick PkgConfig::TESSERACT PkgConfig::XLIBS Threads::Threads ZLIB::ZLIB)

qt_add_resources(RESOURCES resources.qrc)
add_executable(poe2-gig-trade src/main.cpp ${RESOURCES})
target_link_libraries(poe2-gig-trade PRIVATE core Qt6::Widgets Qt6::Qml)
target_compile_definitions(poe2-gig-trade PRIVATE APP_VERSION="${PROJECT_VERSION}")

include(GNUInstallDirs)
install(TARGETS poe2-gig-trade)
# KWin only lets programs take screenshots if their .desktop file asks for it, matched by full path.
configure_file(packaging/poe2-gig-trade.desktop.in poe2-gig-trade.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/poe2-gig-trade.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/poe2-gig-trade.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES THIRD_PARTY.txt DESTINATION ${CMAKE_INSTALL_DOCDIR})

option(BUILD_TESTING "Build the tests" ON)
if(BUILD_TESTING)
  enable_testing()
  find_package(Qt6 REQUIRED COMPONENTS Test)
  add_executable(tests tests/tests.cpp ${RESOURCES})
  target_link_libraries(tests PRIVATE core Qt6::Test)
  target_include_directories(tests PRIVATE src)
  target_compile_definitions(tests PRIVATE TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")
  add_test(NAME tests COMMAND tests)
  set_tests_properties(tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
