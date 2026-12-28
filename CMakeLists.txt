# Crimson Skies: High Road to Revenge (original Xbox), statically recompiled

cmake_minimum_required(VERSION 3.25)
# the release version: the launcher shows it and compares it with GitHub's latest release (src/common/updater.cpp);
# tools/make_release.ps1 packs this version
project(crimsonskies VERSION 1.29.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Use the shared generator with the port's own runtime, headers and XDK.
include(switch/tools/recompiler.cmake)
set(XBE_RECOMP_DIR "${xbe_sdk_SOURCE_DIR}")
set(SDK "${CMAKE_CURRENT_SOURCE_DIR}/sdk")

# Linux (milestone M0, headless): the runtime and the generated code in one executable, the game's hooks that need no
# Windows, a stand-in GameInfo; the Windows launcher, updater, keyboard and mouse and the rest stay out
# macOS builds the same way (tools/build_mac.sh), natively for Apple Silicon, with MoltenVK as the Vulkan driver
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR ANDROID)
    include(${SDK}/cmake/XbeRecomp-linux.cmake)
    # tools/ci_linux.sh: first only the recompiler, which then makes the folder XBE_GEN_DIR names
    if(XBE_RECOMP_ONLY)
        return()
    endif()
    set(LINUX_HOST_SOURCES
        src/common/widescreen.cpp src/common/frame_rate.cpp src/common/cheats.cpp src/common/head_look.cpp
        src/common/draw_distance.cpp src/common/view_cull.cpp src/common/maneuver.cpp src/common/campaign_hooks.cpp
        src/common/campaign_scenes.cpp src/common/campaign_build.cpp src/common/campaign_files.cpp
        src/common/campaign_paint.cpp src/common/campaign_pictures.cpp src/common/campaign_tables.cpp
        src/common/campaign_planes.cpp src/common/dlc.cpp third_party/miniz/miniz.c
        src/linux/game_info_linux.cpp src/linux/data_root_linux.cpp
        src/linux/text_art_linux.cpp src/linux/kbm_linux.cpp)
    # the other xbe the build accepts: the retail one with the media patch of extract-xiso (src/common/game_info.cpp)
    set(XBE_EXTRA_SHA1 65f5d29d6ea165fdee110790040a569ca2aa6a5f
        05f06eee9c6d494a94cf8739db9501ad1eba7e0b)  # and the Australian Store copy (issue #24)
    # miniz (MIT, third_party/miniz), for the downloads' zips
    add_xbe_image_linux(CrimsonSkies default.xbe ${LINUX_HOST_SOURCES})
    target_include_directories(CrimsonSkies_host PRIVATE third_party/miniz)
    target_compile_definitions(CrimsonSkies_host PRIVATE MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
    target_compile_definitions(CrimsonSkies_host PRIVATE CS_VERSION="${PROJECT_VERSION}")
    if(ANDROID AND TARGET csdisc)  # the setup screen's library also imports the DLC
        target_sources(csdisc PRIVATE src/linux/dlc_jni_android.cpp src/common/dlc.cpp third_party/miniz/miniz.c
            ${SDK}/runtime/core/log.cpp ${SDK}/runtime/kernel/crypto.cpp)
        target_include_directories(csdisc PRIVATE third_party/miniz)
        target_compile_definitions(csdisc PRIVATE MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
        target_link_libraries(csdisc PRIVATE log)
    endif()
    # with -DXBE_BUILD_RECOMP=ON: <build>/dist, the folder a player's copy ships (the driver that builds the game's code
    # on first start, xbe_recomp, the recipe); no generated code in it
    if(XBE_BUILD_RECOMP AND NOT APPLE)
        add_xbe_first_start_linux(CrimsonSkies-game ${CMAKE_CURRENT_SOURCE_DIR}/config/game.toml
            ${CMAKE_CURRENT_SOURCE_DIR}/sdk/xdk)
    endif()
    return()
endif()

include(${SDK}/cmake/XbeRecomp.cmake)

file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp)
list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/game/")
# the Linux stand-ins (the Linux target lists them itself) are not for the Windows build
list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/linux/")

# partitions as xbe_symbols wrote them into config/game.toml
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS config/game.toml)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/config/game.toml)
    file(STRINGS config/game.toml GAME_PARTITIONS REGEX "^partitions *=")
    string(REGEX MATCH "[0-9]+" GAME_PARTITIONS "${GAME_PARTITIONS}")
endif()
# no config yet: build.bat writes it with xbe_symbols, the change reconfigures
if(NOT GAME_PARTITIONS)
    set(GAME_PARTITIONS 8)
endif()

# target name = GAME_EXE in build.bat, xbe = GAME_XBE
add_xbe_image(CrimsonSkies default.xbe game.toml ${GAME_PARTITIONS} game)

# config/title_update.txt, the title update's merge list (src/common/xbe_merge.cpp), as strings in the executable
set(TITLE_UPDATE_CPP ${CMAKE_CURRENT_BINARY_DIR}/title_update.cpp)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS config/title_update.txt)
file(STRINGS config/title_update.txt TITLE_UPDATE_LINES REGEX "^[a-z]")
list(TRANSFORM TITLE_UPDATE_LINES REPLACE "(.+)" "    \"\\1\\\\n\",\n")
list(JOIN TITLE_UPDATE_LINES "" TITLE_UPDATE_LINES)
file(CONFIGURE OUTPUT ${TITLE_UPDATE_CPP} @ONLY CONTENT
    "extern const char* const kTitleUpdateList[];\nconst char* const kTitleUpdateList[] = {\n@TITLE_UPDATE_LINES@    nullptr};\n")
target_sources(CrimsonSkies PRIVATE ${TITLE_UPDATE_CPP})

# the pre-game launcher (src/common/launcher.cpp) draws with ImGui on Direct3D 11, before the game's window
target_sources(CrimsonSkies PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
# miniz (MIT, third_party/miniz): the updater's unzip; no tar.exe under Wine/Proton
target_sources(CrimsonSkies PRIVATE third_party/miniz/miniz.c)
target_include_directories(CrimsonSkies PRIVATE third_party/miniz)
target_compile_definitions(CrimsonSkies PRIVATE MINIZ_NO_ZLIB_COMPATIBLE_NAMES MINIZ_NO_DEFLATE_APIS)
target_link_libraries(CrimsonSkies PRIVATE d3d11 comdlg32 winhttp bcrypt ole32)
# SDL3's headers for the flight stick reader (src/common/hotas.cpp); the SDK links the static library
target_include_directories(CrimsonSkies PRIVATE $<TARGET_PROPERTY:SDL3::SDL3-static,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(CrimsonSkies PRIVATE CS_VERSION="${PROJECT_VERSION}")
