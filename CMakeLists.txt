# Crimson Skies: High Road to Revenge (original Xbox), statically recompiled

cmake_minimum_required(VERSION 3.25)
# the release version: the launcher shows it and compares it with GitHub's latest release (src/common/updater.cpp);
# tools/make_release.ps1 packs this version
project(crimsonskies VERSION 1.19.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# the SDK: sdk/ here, two folders up inside the SDK's templates, a checkout beside this repository, else downloaded
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/sdk/cmake/XbeRecomp.cmake)
    set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/sdk)
elseif(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/XbeRecomp.cmake)
    set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/../..)
elseif(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../XboxXBE-Recomp/cmake/XbeRecomp.cmake)
    set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/../XboxXBE-Recomp)
else()
    include(FetchContent)
    FetchContent_Declare(xbe_sdk GIT_REPOSITORY https://github.com/TGP482/XboxXBE-Recomp.git GIT_TAG main)
    FetchContent_MakeAvailable(xbe_sdk)
    set(SDK ${xbe_sdk_SOURCE_DIR})
endif()
include(${SDK}/cmake/XbeRecomp.cmake)

file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp)
list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/game/")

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

# the pre-game launcher (src/common/launcher.cpp) draws with ImGui on Direct3D 11, before the game's window
target_sources(CrimsonSkies PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
# miniz (MIT, third_party/miniz): the updater's unzip; no tar.exe under Wine/Proton
target_sources(CrimsonSkies PRIVATE third_party/miniz/miniz.c)
target_include_directories(CrimsonSkies PRIVATE third_party/miniz)
target_compile_definitions(CrimsonSkies PRIVATE MINIZ_NO_ZLIB_COMPATIBLE_NAMES MINIZ_NO_DEFLATE_APIS)
target_link_libraries(CrimsonSkies PRIVATE d3d11 comdlg32 winhttp bcrypt)
# SDL3's headers for the flight stick reader (src/common/hotas.cpp); the SDK links the static library
target_include_directories(CrimsonSkies PRIVATE $<TARGET_PROPERTY:SDL3::SDL3-static,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(CrimsonSkies PRIVATE CS_VERSION="${PROJECT_VERSION}")
