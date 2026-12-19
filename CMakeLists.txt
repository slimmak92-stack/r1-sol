cmake_minimum_required(VERSION 3.21)
project(chabar_asi LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static CRT: the .asi must load on PCs without the VC++ redistributable. Set before FetchContent
# so safetyhook / zydis / minhook use the same runtime.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# safetyhook needs Zydis; let it fetch its own copy.
set(SAFETYHOOK_FETCH_ZYDIS ON CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG        v1.3.3
)

FetchContent_Declare(
    safetyhook
    GIT_REPOSITORY https://github.com/cursey/safetyhook.git
    GIT_TAG        v0.6.4
)
FetchContent_MakeAvailable(minhook safetyhook)

set(MINHOOK_SOURCES
    "${minhook_SOURCE_DIR}/src/buffer.c"
    "${minhook_SOURCE_DIR}/src/hook.c"
    "${minhook_SOURCE_DIR}/src/trampoline.c"
    "${minhook_SOURCE_DIR}/src/hde/hde32.c"
)

add_library(chabar SHARED
    src/main.cpp
    src/EarlyPatches.cpp
    src/FpsFixes.cpp
    src/SampDamageFix.cpp
    src/LightPools.cpp
    src/Dirt.cpp
    src/ReloadRing.cpp
    src/Crosshair.cpp
    src/ScreenFx.cpp
    src/Labels.cpp
    src/RemoveCap.cpp
    src/ChatLogs.cpp
    src/Watchdog.cpp
    src/CodsmpGuard.cpp
    src/ClientFixes.cpp
    src/StockGuards.cpp
    src/AddonFix.cpp
    src/BulletTraces.cpp
    src/LowGfx.cpp
    ${MINHOOK_SOURCES}
)

target_include_directories(chabar PRIVATE
    "${minhook_SOURCE_DIR}/include"
    "${minhook_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(chabar PRIVATE _CRT_SECURE_NO_WARNINGS)

target_link_libraries(chabar PRIVATE d3d9 safetyhook)

# ---- Snow (needs plugin-sdk: RenderWare + CWorld/CCamera/CTimeCycle types) ----
# Configure with  -DPLUGIN_SDK_DIR=C:/path/to/plugin-sdk  (a checkout whose output/lib/plugin.lib is built for GTA SA 1.0 US,
# static CRT /MT, 32-bit). Without it the .asi builds exactly as before, minus snow.
set(PLUGIN_SDK_DIR "" CACHE PATH "plugin-sdk checkout (enables the snow module)")
if(PLUGIN_SDK_DIR AND EXISTS "${PLUGIN_SDK_DIR}/plugin_sa")
    target_sources(chabar PRIVATE
        src/snow/Snow.cpp src/snow/SnowFall.cpp src/snow/SnowGround.cpp src/snow/SnowPerf.cpp src/snow/SnowHost.cpp)
    target_include_directories(chabar PRIVATE
        "${PLUGIN_SDK_DIR}/plugin_sa"
        "${PLUGIN_SDK_DIR}/plugin_sa/game_sa"
        "${PLUGIN_SDK_DIR}/plugin_sa/game_sa/rw"
        "${PLUGIN_SDK_DIR}/shared"
        "${PLUGIN_SDK_DIR}/shared/game")
    target_compile_definitions(chabar PRIVATE R1_SNOW GTASA PLUGIN_SGV_10US)
    find_library(PLUGIN_SA_LIB NAMES plugin PATHS "${PLUGIN_SDK_DIR}/output/lib" NO_DEFAULT_PATH)
    if(NOT PLUGIN_SA_LIB)
        message(FATAL_ERROR "plugin.lib not found in ${PLUGIN_SDK_DIR}/output/lib -- build plugin-sdk first")
    endif()
    target_link_libraries(chabar PRIVATE "${PLUGIN_SA_LIB}")
    message(STATUS "chabar: snow module ON")
else()
    message(STATUS "chabar: snow module OFF (set PLUGIN_SDK_DIR to enable)")
endif()

set_target_properties(chabar PROPERTIES
    OUTPUT_NAME "chabar"
    SUFFIX ".asi"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

if(MSVC)
    target_compile_definitions(chabar PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(chabar PRIVATE /O2 /Oi /Ot /GL /fp:fast /W3)
    target_link_options(chabar PRIVATE /LTCG)
endif()
