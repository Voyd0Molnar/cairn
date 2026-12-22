cmake_minimum_required(VERSION 3.21)
project(cairn VERSION 0.20.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Sql Network Widgets Concurrent Test LinguistTools)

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
    src/core/manifest.cpp
    src/core/watcher.cpp
    src/core/sysmetrics.cpp
    src/core/gamelogs.cpp
    src/core/move.cpp
    src/core/launchopts.cpp
    src/core/displays.cpp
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
    src/app/watchmain.cpp
    src/app/performancepanel.cpp
    src/app/launchpanel.cpp
    src/app/gamelogspanel.cpp
    src/app/service.cpp
    resources/resources.qrc
)
target_link_libraries(cairn PRIVATE slc_core Qt6::Widgets Qt6::Concurrent Qt6::Network)
target_compile_options(cairn PRIVATE -Wall -Wextra)
# Translations are compiled from translations/*.ts and built into the binary.
# To refresh the .ts after changing strings:
#   /usr/lib/qt6/bin/lupdate -no-obsolete -locations none src -ts translations/cairn_pl.ts \
#       translations/cairn_de.ts translations/cairn_ru.ts translations/cairn_da.ts
#   python3 translations/fill.py --list    (only when strings were added: renumbers strings.txt)
#   python3 translations/fill.py
# English plural forms ("1 game", "2 games"): see translations/en_plurals.py.
set(slc_ts_files translations/cairn_en.ts translations/cairn_pl.ts translations/cairn_de.ts translations/cairn_ru.ts translations/cairn_da.ts)
if(Qt6_VERSION VERSION_LESS 6.7)
    # Qt 6.4 (Ubuntu 24.04, Mint 22) knows only the form with a target; it makes cairn_lrelease too.
    qt_add_lrelease(cairn TS_FILES ${slc_ts_files} QM_FILES_OUTPUT_VARIABLE slc_qm_files)
else()
    qt_add_lrelease(TS_FILES ${slc_ts_files} QM_FILES_OUTPUT_VARIABLE slc_qm_files)
endif()
qt_add_resources(cairn "translations" PREFIX "/i18n" BASE ${CMAKE_CURRENT_BINARY_DIR} FILES ${slc_qm_files})
install(TARGETS cairn RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/io.github.re_v0.Cairn.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# What software centres show about the program (AppStream).
install(FILES packaging/io.github.re_v0.Cairn.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES packaging/io.github.re_v0.Cairn.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES README.md docs/SPEC.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
# Background save backups: a systemd user unit and an OpenRC user service.
install(FILES packaging/systemd/cairn-watch.service packaging/systemd/cairn-monitor.service DESTINATION ${CMAKE_INSTALL_PREFIX}/lib/systemd/user)
# For launch options: a native game without the Steam Runtime.
install(PROGRAMS packaging/bin/cairn-system-libs DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS packaging/openrc/cairn-watch packaging/openrc/cairn-monitor DESTINATION ${CMAKE_INSTALL_FULL_SYSCONFDIR}/user/init.d)

foreach(t vdf scanner mounts sizes restore proton telemetry variants saves cleanup manifest sysmetrics gamelogs move launchopts)
    add_executable(tst_${t} tests/tst_${t}.cpp)
    target_link_libraries(tst_${t} PRIVATE slc_core Qt6::Test)
    add_test(NAME ${t} COMMAND tst_${t})
endforeach()
# The translations: read the .ts sources and the compiled .qm files.
add_executable(tst_i18n tests/tst_i18n.cpp)
target_link_libraries(tst_i18n PRIVATE Qt6::Core Qt6::Test)
target_compile_definitions(tst_i18n PRIVATE CAIRN_TS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/translations"
                                            CAIRN_QM_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(tst_i18n cairn_lrelease)
add_test(NAME i18n COMMAND tst_i18n)
add_test(NAME system-libs COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/system-libs.sh
         ${CMAKE_CURRENT_SOURCE_DIR}/packaging/bin/cairn-system-libs)
find_program(APPSTREAMCLI appstreamcli)
if(APPSTREAMCLI)
    add_test(NAME metainfo COMMAND ${APPSTREAMCLI} validate --no-net
             ${CMAKE_CURRENT_SOURCE_DIR}/packaging/io.github.re_v0.Cairn.metainfo.xml)
endif()

# The Vulkan layer that records frame times for the Telemetry tab (games started
# with CAIRN_FRAMES=1). Needs only the Vulkan headers; no Qt, no Vulkan library.
option(CAIRN_FRAME_LAYER "Build the frame time Vulkan layer" ON)
if(CAIRN_FRAME_LAYER)
    find_path(VULKAN_LAYER_HEADER vulkan/vk_layer.h REQUIRED)
    add_library(cairn_frames SHARED src/layer/cairn_frames.cpp)
    target_include_directories(cairn_frames PRIVATE ${VULKAN_LAYER_HEADER})
    set_target_properties(cairn_frames PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    target_compile_options(cairn_frames PRIVATE -Wall -Wextra)
    # -Bsymbolic: calls inside the layer stay inside it, whatever the game links.
    target_link_options(cairn_frames PRIVATE -Wl,--no-undefined -Wl,-z,defs -Wl,-Bsymbolic)
    # Installed: found by name in the library path. In the build tree: by full path, for tests.
    set(LAYER_PATH "libcairn_frames.so")
    configure_file(packaging/vulkan/cairn_frames.json.in ${CMAKE_CURRENT_BINARY_DIR}/layer/install/cairn_frames.json @ONLY)
    set(LAYER_PATH "${CMAKE_CURRENT_BINARY_DIR}/libcairn_frames.so")
    configure_file(packaging/vulkan/cairn_frames.json.in ${CMAKE_CURRENT_BINARY_DIR}/layer/build/cairn_frames.json @ONLY)
    install(TARGETS cairn_frames LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})

    # The same layer for 32-bit games (many older Windows games under Proton are): built with
    # -m32 when the compiler can, installed to lib32. The layer manifest names the library
    # without a path, so each loader picks the one that fits its process.
    option(CAIRN_FRAME_LAYER32 "Also build the frame time layer for 32-bit games" ON)
    if(CAIRN_FRAME_LAYER32)
        include(CheckCXXSourceCompiles)
        set(CMAKE_REQUIRED_FLAGS -m32)
        set(CMAKE_REQUIRED_LINK_OPTIONS -m32)
        check_cxx_source_compiles("#include <mutex>\nint main() { std::mutex m; m.lock(); m.unlock(); return 0; }" CAIRN_HAVE_M32)
        unset(CMAKE_REQUIRED_FLAGS)
        unset(CMAKE_REQUIRED_LINK_OPTIONS)
        if(CAIRN_HAVE_M32)
            add_library(cairn_frames32 SHARED src/layer/cairn_frames.cpp)
            target_include_directories(cairn_frames32 PRIVATE ${VULKAN_LAYER_HEADER})
            set_target_properties(cairn_frames32 PROPERTIES OUTPUT_NAME cairn_frames
                                  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/lib32
                                  CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
            target_compile_options(cairn_frames32 PRIVATE -m32 -Wall -Wextra)
            target_link_options(cairn_frames32 PRIVATE -m32 -Wl,--no-undefined -Wl,-z,defs -Wl,-Bsymbolic)
            set(LAYER_PATH "${CMAKE_CURRENT_BINARY_DIR}/lib32/libcairn_frames.so")
            configure_file(packaging/vulkan/cairn_frames.json.in ${CMAKE_CURRENT_BINARY_DIR}/layer/build32/cairn_frames.json @ONLY)
            # Where the system looks for 32-bit libraries: lib32 on Arch, lib on Fedora,
            # lib/i386-linux-gnu on Debian and Ubuntu.
            set(CAIRN_LIB32_DIR "lib32" CACHE STRING "32-bit library directory, relative to the prefix")
            install(TARGETS cairn_frames32 LIBRARY DESTINATION ${CMAKE_INSTALL_PREFIX}/${CAIRN_LIB32_DIR})
        else()
            message(STATUS "No 32-bit compiler support (lib32-glibc, lib32-gcc-libs): the frame layer is 64-bit only")
        endif()
    endif()
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/layer/install/cairn_frames.json
            DESTINATION ${CMAKE_INSTALL_DATADIR}/vulkan/implicit_layer.d)
endif()

# Fedora and Debian/Ubuntu packages: `cpack -G RPM` or `cpack -G DEB` in the build dir, after
# building with -DCMAKE_INSTALL_PREFIX=/usr (see packaging/linux/build-in-container.sh). The Arch package has its
# own PKGBUILD.
set(CPACK_PACKAGE_NAME "cairn")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_VENDOR "re-v0")
set(CPACK_PACKAGE_CONTACT "re-v0 <bird_of_hermes77@disroot.org>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Map of what Steam keeps where on Linux, with save backups, Proton restore points and frame time telemetry")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/Voyd0Molnar/cairn")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION "games")
# Library dependencies of the 64-bit files come from dpkg-shlibdeps. The SQLite driver and the
# SVG icon engine are Qt plugins it cannot see; the 32-bit layer runs only inside 32-bit games,
# whose libraries Steam brings.
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt6sql6-sqlite, qt6-svg-plugins | libqt6svg6")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "libnotify-bin, libvulkan1")
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_RELEASE 1)
set(CPACK_RPM_PACKAGE_RELEASE_DIST ON)
set(CPACK_RPM_PACKAGE_LICENSE "MPL-2.0")
set(CPACK_RPM_PACKAGE_DESCRIPTION
    "Maps game files, Proton prefixes, shader caches and Workshop content across every Steam library and disk; keeps save backups apart from Steam Cloud, restore points of Proton prefixes, frame time telemetry and game logs.")
set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtbase, qt6-qtbase-gui, qt6-qtsvg")
set(CPACK_RPM_PACKAGE_SUGGESTS "libnotify, vulkan-loader")
# Qt is named by hand; automatic requires would also demand the 32-bit libraries of the
# 32-bit layer, which only ever runs inside 32-bit games that bring them.
set(CPACK_RPM_PACKAGE_AUTOREQ OFF)
# Directories that other packages own: listing them here would make dnf report a conflict.
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    /usr/share/applications
    /usr/share/metainfo
    /usr/share/icons
    /usr/share/icons/hicolor
    /usr/share/icons/hicolor/scalable
    /usr/share/icons/hicolor/scalable/apps
    /usr/share/vulkan
    /usr/share/vulkan/implicit_layer.d
    /usr/lib/systemd
    /usr/lib/systemd/user
    /etc/user
    /etc/user/init.d)
include(CPack)
