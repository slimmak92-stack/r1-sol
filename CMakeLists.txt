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
    src/Recoil.cpp
    src/SilentFixes.cpp
    ${MINHOOK_SOURCES}
)

target_include_directories(chabar PRIVATE
    "${minhook_SOURCE_DIR}/include"
    "${minhook_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_definitions(chabar PRIVATE _CRT_SECURE_NO_WARNINGS)

target_link_libraries(chabar PRIVATE d3d9 safetyhook gdi32)

# tagOnPlayer keeps its own settings: C++17, UTF-8 sources
add_library(tagonplayer OBJECT
    src/tag/TagOnPlayer.cpp
    src/tag/chat_bubble.cpp
    src/tag/chat_bubble_stack.cpp
    src/tag/render_loop_hook.cpp
)
set_target_properties(tagonplayer PROPERTIES CXX_STANDARD 17)
target_include_directories(tagonplayer PRIVATE "${minhook_SOURCE_DIR}/include")
target_compile_definitions(tagonplayer PRIVATE _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(tagonplayer PRIVATE /utf-8 /O2 /GL)
endif()
target_sources(chabar PRIVATE $<TARGET_OBJECTS:tagonplayer>)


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
