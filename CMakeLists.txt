cmake_minimum_required(VERSION 3.21)
project(SteamLibraryCartographer VERSION 0.6.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.10 REQUIRED COMPONENTS Core Sql Network Widgets Concurrent Test)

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
)
target_include_directories(slc_core PUBLIC src/core)
target_link_libraries(slc_core PUBLIC Qt6::Core Qt6::Sql)
target_compile_definitions(slc_core PUBLIC SLC_VERSION="${PROJECT_VERSION}")
target_compile_options(slc_core PRIVATE -Wall -Wextra)

add_executable(steam-cartographer
    src/app/main.cpp
    src/app/mainwindow.cpp
    src/app/mapmodel.cpp
    src/app/restorepanel.cpp
    src/app/telemetrypanel.cpp
    src/app/prefixbrowser.cpp
    src/app/variantspanel.cpp
    src/app/theme.cpp
    src/app/libraryview.cpp
    resources/resources.qrc
)
target_link_libraries(steam-cartographer PRIVATE slc_core Qt6::Widgets Qt6::Concurrent Qt6::Network)
target_compile_options(steam-cartographer PRIVATE -Wall -Wextra)
install(TARGETS steam-cartographer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/io.github.re_v0.SteamLibraryCartographer.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

foreach(t vdf scanner mounts sizes restore proton telemetry variants)
    add_executable(tst_${t} tests/tst_${t}.cpp)
    target_link_libraries(tst_${t} PRIVATE slc_core Qt6::Test)
    add_test(NAME ${t} COMMAND tst_${t})
endforeach()
