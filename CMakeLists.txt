cmake_minimum_required(VERSION 3.21)
project(cairn VERSION 0.9.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.10 REQUIRED COMPONENTS Core Sql Network Widgets Concurrent Test LinguistTools)

include(GNUInstallDirs)
enable_testing()

add_library(slc_core STATIC
    src/core/vdf.cpp
    src/core/appinfo.cpp
    src/core/steamlocator.cpp
    src/core/mounts.cpp
    src/core/sizes.cpp
    src/core/scanner.cpp
    src/core/report.cpp
    src/core/fsops.cpp
    src/core/restore.cpp
    src/core/localdb.cpp
    src/core/proton.cpp
    src/core/telemetry.cpp
    src/core/protondb.cpp
    src/core/variants.cpp
    src/core/covers.cpp
    src/core/saves.cpp
    src/core/cleanup.cpp
)
target_include_directories(slc_core PUBLIC src/core)
target_link_libraries(slc_core PUBLIC Qt6::Core Qt6::Sql)
target_compile_definitions(slc_core PUBLIC SLC_VERSION="${PROJECT_VERSION}")
target_compile_options(slc_core PRIVATE -Wall -Wextra)

add_executable(cairn
    src/app/main.cpp
    src/app/mainwindow.cpp
    src/app/mapmodel.cpp
    src/app/restorepanel.cpp
    src/app/telemetrypanel.cpp
    src/app/prefixbrowser.cpp
    src/app/variantspanel.cpp
    src/app/theme.cpp
    src/app/libraryview.cpp
    src/app/savespanel.cpp
    src/app/overviewpanel.cpp
    src/app/cleanupdialog.cpp
    src/app/charts.cpp
    resources/resources.qrc
)
target_link_libraries(cairn PRIVATE slc_core Qt6::Widgets Qt6::Concurrent Qt6::Network)
target_compile_options(cairn PRIVATE -Wall -Wextra)
# Translations are compiled from translations/*.ts and built into the binary.
# To refresh the .ts after changing strings:
#   /usr/lib/qt6/bin/lupdate -no-obsolete -locations none src -ts translations/cairn_pl.ts
#   python3 translations/fill.py
qt_add_lrelease(TS_FILES translations/cairn_pl.ts QM_FILES_OUTPUT_VARIABLE slc_qm_files)
qt_add_resources(cairn "translations" PREFIX "/i18n" BASE ${CMAKE_CURRENT_BINARY_DIR} FILES ${slc_qm_files})
install(TARGETS cairn RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/io.github.re_v0.Cairn.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/io.github.re_v0.Cairn.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES README.md docs/SPEC.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

foreach(t vdf scanner mounts sizes restore proton telemetry variants saves cleanup)
    add_executable(tst_${t} tests/tst_${t}.cpp)
    target_link_libraries(tst_${t} PRIVATE slc_core Qt6::Test)
    add_test(NAME ${t} COMMAND tst_${t})
endforeach()
