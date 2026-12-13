cmake_minimum_required(VERSION 3.24)
if(POLICY CMP0184)
  cmake_policy(SET CMP0184 NEW) # MSVC_RUNTIME_CHECKS property
endif()
project(sm2_loader VERSION 0.4.4 LANGUAGES C CXX) # Spider-Man 2 (Xbox World) PC port (derived from black-pc by way of zero2-pc)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "The loader must be 32-bit: configure with -A Win32 (or use the 'win32' preset).")
endif()
if(NOT MSVC)
  message(FATAL_ERROR "MSVC (cl or clang-cl) is required: the loader uses MSVC x86 inline asm and linker options.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

find_program(PROMPT_PYTHON NAMES python REQUIRED)
set(prompt_source "${CMAKE_CURRENT_SOURCE_DIR}/art/prompts")
set(prompt_output "${CMAKE_CURRENT_BINARY_DIR}/prompt_art")
file(GLOB prompt_pngs CONFIGURE_DEPENDS "${prompt_source}/*/*.png")
add_custom_command(
  OUTPUT "${prompt_output}/prompt_index.inc" "${prompt_output}/prompt_atlas.rc" "${prompt_output}/prompt_atlas.png"
  COMMAND "${PROMPT_PYTHON}" -I "${CMAKE_CURRENT_SOURCE_DIR}/art/pack_prompts.py" "${prompt_source}" "${prompt_output}"
  DEPENDS art/pack_prompts.py art/art_ids.h src/sm2_keys.h "${prompt_source}/manifest.json" ${prompt_pngs}
  VERBATIM)
add_custom_target(sm2_prompt_art DEPENDS "${prompt_output}/prompt_index.inc" "${prompt_output}/prompt_atlas.rc" "${prompt_output}/prompt_atlas.png")

# sm2rt.dll: XBE loader, HLE kernel, hooks. Everything that is real code lives here.
add_library(sm2rt SHARED
  src/main.cpp
  src/log.cpp
  src/xbe.cpp
  src/image.cpp
  src/xthread.cpp
  src/hooks.cpp
  src/timing.cpp
  src/audio/reverb.cpp
  src/settings.cpp
  src/sm2_patches.cpp
  src/sm2_hud.cpp
  src/sm2_city_map.cpp
  src/sm2_game_options.cpp
  src/sm2_mousecam.cpp
  src/sm2_camera.cpp
  src/sm2_webaim.cpp
  src/sm2_crosshair.cpp
  src/sm2_prompts.cpp
  src/sm2_prompt_input.cpp
  "${prompt_output}/prompt_atlas.rc"
  src/sm2_testlog.cpp
  src/sm2_uimouse.cpp
  src/sm2_uimouse_native.cpp
  src/sm2_uimouse_test.cpp
  src/sm2_gamedo.cpp
  src/sm2_splash.cpp
  src/sm2_menu.cpp
  src/sm2_gametext.cpp
  src/sm2_progress.cpp
  src/sm2_pages.cpp
  src/sm2_batch3.cpp
  src/sm2_subtitles.cpp
  src/sm2_english_subs.cpp
  src/menu/menu_canvas.cpp
  src/menu/menu_pages.cpp
  art/art.rc
  src/perf.cpp
  src/sha1.cpp
  src/kernel/ktable.cpp
  src/kernel/k_memory.cpp
  src/kernel/k_thread.cpp
  src/kernel/k_sync.cpp
  src/kernel/k_dpc.cpp
  src/kernel/k_file.cpp
  src/kernel/k_rtl.cpp
  src/kernel/k_misc.cpp
  src/kernel/k_extra.cpp
  src/d3d/dispatch.cpp
  src/d3d/device.cpp
  src/d3d/rt_sync.cpp
  src/d3d/host.cpp
  src/d3d/pushbuf.cpp
  src/d3d/draw.cpp
  src/d3d/formats.cpp
  src/d3d/resources.cpp
  src/d3d/texture.cpp
  src/d3d/vshader.cpp
  src/d3d/nv2a_vsh.cpp
  src/d3d/nv2a_psh.cpp
  src/d3d/pshader.cpp
  src/d3d/compiler.cpp
  src/d3d/sm2_d3d.cpp
  src/audio/dsound.cpp
  src/audio/output.cpp
  src/input/xinput.cpp
  src/input/ps_pad.cpp
  src/input/gamepads.cpp
)
add_dependencies(sm2rt sm2_prompt_art)
target_include_directories(sm2rt PRIVATE src "${prompt_output}")
target_compile_definitions(sm2rt PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE
  SM2_VERSION="${PROJECT_VERSION}")
target_compile_options(sm2rt PRIVATE /W3 /utf-8 /EHsc)
if(SM2_WERROR)
  target_compile_options(sm2rt PRIVATE /WX)
endif()
target_link_libraries(sm2rt PRIVATE ntdll bcrypt d3d9 d2d1 dwrite delayimp windowscodecs ole32 user32 gdi32 winmm dbghelp advapi32 shell32 hid setupapi)
target_link_options(sm2rt PRIVATE /SAFESEH:NO /MAP /INCREMENTAL:NO /OPT:REF
  /DELAYLOAD:d2d1.dll /DELAYLOAD:dwrite.dll) # the pause menu's only: loaded when it first opens, the start as before

# sm2.exe: tiny stub with no CRT. Linked at 0x10000 with a large BSS so its own image owns the
# XBE's address range (0x10000-0x53fc40) before Windows can place heaps or stacks there.
# sm2rt.dll then maps the XBE over this image (headers included) and never returns.
add_executable(sm2 stub/stub.c)
target_link_libraries(sm2 PRIVATE sm2rt kernel32)
set_property(TARGET sm2 PROPERTY MSVC_RUNTIME_CHECKS "")
target_compile_options(sm2 PRIVATE /GS- /Gs999999)
target_link_options(sm2 PRIVATE
  /BASE:0x10000 /FIXED /DYNAMICBASE:NO /NXCOMPAT:NO /SAFESEH:NO /LARGEADDRESSAWARE
  /NODEFAULTLIB /ENTRY:StubEntry /SUBSYSTEM:WINDOWS /MANIFEST:NO /INCREMENTAL:NO)

# SM2Launcher.exe: settings (sm2.ini) and starting the game. Direct2D / DirectWrite, no other runtime.
add_executable(SM2Launcher WIN32 launcher/launcher.cpp launcher/launcher.rc src/input/ps_pad.cpp src/input/gamepads.cpp)
target_compile_definitions(SM2Launcher PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE WIN32_LEAN_AND_MEAN
  SM2_VERSION_W=L"${PROJECT_VERSION}")
target_compile_options(SM2Launcher PRIVATE /W3 /utf-8 /EHsc)
if(SM2_WERROR)
  target_compile_options(SM2Launcher PRIVATE /WX)
endif()
target_link_libraries(SM2Launcher PRIVATE d2d1 dwrite dwmapi windowscodecs bcrypt shell32 ole32 user32 gdi32 hid setupapi winhttp)
# The GitHub repository (owner/name) the launcher checks for releases and opens for issue reports. Empty: both rows
# stay visible but disabled. The CI build passes its own repository.
set(SM2_UPDATE_REPO "w1284603830/WebBug2" CACHE STRING "GitHub owner/repo for the launcher's update check and issue page (empty = off)")
if(SM2_UPDATE_REPO)
  if(NOT SM2_UPDATE_REPO MATCHES "^[A-Za-z0-9-]+/[A-Za-z0-9._-]+$")
    message(FATAL_ERROR "SM2_UPDATE_REPO must look like owner/repo, got '${SM2_UPDATE_REPO}'")
  endif()
  target_compile_definitions(SM2Launcher PRIVATE SM2_REPO_W=L"${SM2_UPDATE_REPO}")
endif()
target_link_options(SM2Launcher PRIVATE /INCREMENTAL:NO /OPT:REF)

# SDL3 (zlib licence, licenses/SDL3-zlib.txt): controllers other than Xbox ones (PlayStation, Nintendo, generic),
# hot-plug and rumble (input/gamepads.cpp). The official prebuilt VC package is downloaded at configure time, pinned
# by its hash. SDL3.dll goes beside sm2rt.dll and is delay-loaded: without it the port still starts, and PlayStation
# controllers go through input/ps_pad.cpp as before.
option(SM2_SDL3 "Use SDL3 for non-Xbox controllers (downloads the SDL3 VC package)" ON)
if(SM2_SDL3)
  include(FetchContent)
  set(SM2_SDL3_VERSION 3.4.20)
  FetchContent_Declare(sdl3_vc
    URL "https://github.com/libsdl-org/SDL/releases/download/release-${SM2_SDL3_VERSION}/SDL3-devel-${SM2_SDL3_VERSION}-VC.zip"
    URL_HASH SHA256=1ec3009655ee37b1f73e52b3b120acc5afd8abaf9532f3303b1bf1dfe91b5969
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR no-build) # a prebuilt package: populate only
  FetchContent_MakeAvailable(sdl3_vc)
  set(sdl3_root "${sdl3_vc_SOURCE_DIR}")
  if(NOT EXISTS "${sdl3_root}/lib/x86/SDL3.dll" OR NOT EXISTS "${sdl3_root}/include/SDL3/SDL.h")
    message(FATAL_ERROR "SDL3 package incomplete in ${sdl3_root}")
  endif()
  foreach(t sm2rt SM2Launcher)
    target_include_directories(${t} PRIVATE "${sdl3_root}/include")
    target_link_libraries(${t} PRIVATE "${sdl3_root}/lib/x86/SDL3.lib" delayimp)
    target_link_options(${t} PRIVATE /DELAYLOAD:SDL3.dll)
    target_compile_definitions(${t} PRIVATE SM2_HAVE_SDL3=1)
  endforeach()
  add_custom_command(TARGET sm2rt POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${sdl3_root}/lib/x86/SDL3.dll" "$<TARGET_FILE_DIR:sm2rt>"
    VERBATIM)
endif()
