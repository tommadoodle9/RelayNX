# Relay NX — a Horizon-styled homebrew front end for the Nintendo Switch
#
# Built with devkitA64 + libnx against Aurore (https://github.com/JigSawFr/aurore),
# a maintained fork of borealis.
#
#   cmake -B build -DAURORE_PLATFORM=SWITCH -DAURORE_GRAPHICS=DEKO3D
#   cmake --build build --target relaynx.nro
#
cmake_minimum_required(VERSION 3.20...3.31)

set(AURORE_LIBRARY ${CMAKE_CURRENT_SOURCE_DIR}/extern/aurore/library)
if (NOT EXISTS ${AURORE_LIBRARY}/CMakeLists.txt)
    message(FATAL_ERROR "Aurore is missing at extern/aurore: run scripts/bootstrap.sh first")
endif ()

include(${AURORE_LIBRARY}/cmake/commonOption.cmake)
include(${AURORE_LIBRARY}/cmake/toolchain.cmake)

project(relaynx C CXX)

set(VERSION_MAJOR "1")
set(VERSION_MINOR "1")
set(VERSION_ALTER "0")
set(VERSION_BUILD "0")
set(PACKAGE_NAME "dev.relaynx.relay")
# Homebrew: no title id, hbmenu loads the .nro as it is
set(PROJECT_TITLEID "")
set(PROJECT_AUTHOR "Relay NX")
set(PROJECT_ICON ${CMAKE_CURRENT_SOURCE_DIR}/resources/img/icon_256.jpg)
set(PROJECT_RESOURCES ${CMAKE_CURRENT_SOURCE_DIR}/resources)

set(RELAY_SRC
        source/main.cpp
        source/app.cpp
        source/core/ahead.cpp
        source/core/backlog.cpp
        source/core/config.cpp
        source/core/console.cpp
        source/core/covers.cpp
        source/core/feed.cpp
        source/core/files.cpp
        source/core/http.cpp
        source/core/package.cpp
        source/core/picks.cpp
        source/core/recent.cpp
        source/core/json.cpp
        source/core/install.cpp
        source/core/job.cpp
        source/core/keys.cpp
        source/core/ncz.cpp
        source/core/saves.cpp
        source/core/sources.cpp
        source/core/titles.cpp
        source/ui/cells.cpp
        source/ui/rows.cpp
        source/ui/activity/main_activity.cpp
        source/ui/tab/install_tab.cpp
        source/ui/tab/library_tab.cpp
        source/ui/tab/console_tab.cpp
        source/ui/tab/files_tab.cpp
        source/ui/tab/saves_tab.cpp
        source/ui/tab/sources_tab.cpp
)

# The platform's entry point, as on Aurore's demo. Newer Aurore revisions
# carry it in their own target, so it is added here only when it is still a
# loose source file
if (PLATFORM_SWITCH AND EXISTS ${AURORE_LIBRARY}/lib/platforms/switch/switch_wrapper.c)
    list(APPEND RELAY_SRC ${AURORE_LIBRARY}/lib/platforms/switch/switch_wrapper.c)
endif ()

add_subdirectory(${AURORE_LIBRARY} ${CMAKE_BINARY_DIR}/aurore)

program_target(relaynx "${RELAY_SRC}")
set_target_properties(relaynx PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_SCAN_FOR_MODULES OFF)
target_include_directories(relaynx PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source)
target_compile_definitions(relaynx PRIVATE
        RELAYNX_VERSION="${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}")
target_link_libraries(relaynx PRIVATE aurore)

# Sources are fetched with libcurl. On the console switch-curl is built against
# libnx, so its TLS is Nintendo's own ssl service (hardware, in a sysmodule)
# and not mbedtls: there is no AES code of ours in the download path
if (PLATFORM_SWITCH)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
    add_library(relay_curl INTERFACE)
    target_link_libraries(relay_curl INTERFACE PkgConfig::CURL)
else ()
    find_package(CURL REQUIRED)
    add_library(relay_curl INTERFACE)
    target_link_libraries(relay_curl INTERFACE CURL::libcurl)
endif ()
target_link_libraries(relaynx PRIVATE relay_curl)

# libwebp, for the covers the catalogue carries
find_library(WEBP_LIBRARY NAMES webp HINTS ${DEVKITPRO}/portlibs/switch/lib)
if (WEBP_LIBRARY)
    target_link_libraries(relaynx PRIVATE ${WEBP_LIBRARY})
endif ()

# zstd, for taking an NSZ apart
find_library(ZSTD_LIBRARY NAMES zstd HINTS ${DEVKITPRO}/portlibs/switch/lib)
if (ZSTD_LIBRARY)
    target_link_libraries(relaynx PRIVATE ${ZSTD_LIBRARY})
endif ()

# The .nro: the NACP (title, author, version), the resources as its romfs
if (PLATFORM_SWITCH)
    set(NACP_TITLEID)
    if (PROJECT_TITLEID)
        set(NACP_TITLEID --titleid=${PROJECT_TITLEID})
    endif ()
    add_custom_target(${PROJECT_NAME}.nro DEPENDS ${PROJECT_NAME}
            COMMAND ${NX_NACPTOOL_EXE} --create "${PROJECT_NAME}" "${PROJECT_AUTHOR}"
                    "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}" ${PROJECT_NAME}.nacp ${NACP_TITLEID}
            # Aurore's own resources first — its translations, theme colours, XML
            # templates and material — then ours on top of them
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/extern/aurore/resources ${CMAKE_BINARY_DIR}/resources
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_RESOURCES} ${CMAKE_BINARY_DIR}/resources
            COMMAND ${NX_ELF2NRO_EXE} ${PROJECT_NAME}.elf ${PROJECT_NAME}.nro
                    --icon=${PROJECT_ICON} --nacp=${PROJECT_NAME}.nacp --romfsdir=${CMAKE_BINARY_DIR}/resources
            )
endif ()

# The same screens drawn offscreen to PNGs, on this machine, by Aurore's
# harness (scripts/preview.sh): what the app looks like without a console
if (PLATFORM_DESKTOP AND AURORE_BUILD_TESTS)
    # The app's sources, without the entry point the preview replaces
    set(RELAY_PREVIEW_SRC ${RELAY_SRC})
    list(REMOVE_ITEM RELAY_PREVIEW_SRC source/main.cpp)
    add_executable(relaynx-preview tools/preview.cpp ${RELAY_PREVIEW_SRC})
    target_include_directories(relaynx-preview PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source)
    target_link_libraries(relaynx-preview PRIVATE aurore Aurore::test relay_curl ${ZSTD_LIBRARY} ${WEBP_LIBRARY})
    target_compile_definitions(relaynx-preview PRIVATE RELAY_PREVIEW
            RELAYNX_VERSION="${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}")
    if (WIN32)
        target_include_directories(relaynx-preview PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools/desk/windows)
    endif ()
endif ()

# An install, and a download that is interrupted and continued, against a
# content manager that is a directory (tools/harness/fake-libnx): the real
# install.cpp, compiled with its console branch on, so the desk can assert the
# exact sequence a console would see. scripts/harness.sh drives it.
if (PLATFORM_DESKTOP AND AURORE_BUILD_TESTS)
    set(RELAY_HARNESS_SRC ${RELAY_SRC})
    list(REMOVE_ITEM RELAY_HARNESS_SRC source/main.cpp source/core/install.cpp)

    # install.cpp alone is compiled for the Switch, against the stand-in libnx
    add_library(relay_install_switch OBJECT source/core/install.cpp)
    target_compile_definitions(relay_install_switch PRIVATE __SWITCH__)
    target_include_directories(relay_install_switch BEFORE PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/harness/fake-libnx
            ${CMAKE_CURRENT_SOURCE_DIR}/source)
    set_target_properties(relay_install_switch PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)

    add_executable(relaynx-harness
            tools/harness/install_harness.cpp
            tools/harness/fake-libnx/fake_ncm.cpp
            ${RELAY_HARNESS_SRC}
            $<TARGET_OBJECTS:relay_install_switch>)
    target_include_directories(relaynx-harness PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/source
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/harness/fake-libnx)
    target_link_libraries(relaynx-harness PRIVATE aurore Aurore::test relay_curl ${ZSTD_LIBRARY} ${WEBP_LIBRARY})
    target_compile_definitions(relaynx-harness PRIVATE
            RELAYNX_VERSION="${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_ALTER}")
    if (WIN32)
        foreach (target relaynx-harness relay_install_switch)
            target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools/desk/windows)
            target_compile_options(${target} PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/tools/desk/windows/posix.h)
        endforeach ()
    endif ()
    set_target_properties(relaynx-harness PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
endif ()
