cmake_minimum_required(VERSION 3.21)
project(VayRecomp VERSION 0.3.0 LANGUAGES C CXX)

# Shared Sega CD engine: git submodule external/segacdrecomp (mstan/segacdrecomp,
# pinned; tools/vay_engine_setup.sh). patches/segacdrecomp-probe.patch is applied in
# its working tree for capture runs only; the game itself does not need it.
set(SEGACD_ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/external/segacdrecomp"
    CACHE PATH "Shared Sega CD engine source root")
if(NOT EXISTS "${SEGACD_ENGINE_ROOT}/runner/cd/machine.h")
    message(FATAL_ERROR "Sega CD engine not found at ${SEGACD_ENGINE_ROOT}")
endif()
file(STRINGS "${SEGACD_ENGINE_ROOT}/runner/cd/audio_native.h" _vay_savestate_patch
     REGEX "segacd_native_audio_save")
if(NOT _vay_savestate_patch)
    message(FATAL_ERROR "Engine patch missing: run tools/vay_engine_patches.sh (save states need it)")
endif()
if(SEGACD_BUILD_NATIVE_RUNNER AND NOT SEGACD_BIOS_PROBE_MODULE_DIR)
    message(FATAL_ERROR "Generate the owned-input catalogs with tools/vay_generate.py first.")
endif()

set(SEGACD_GAME_TARGET VayRecomp)
set(SEGACD_GAME_SOURCES
    game/standalone.c game/standalone_program.c game/vay_services.c
    game/presentation.c game/presentation_ui.c game/vay_motion.c game/vay_video.c game/vay_mods.c game/vay_ff.c game/vay_state.c game/vay_slots.c game/vay_pads.c game/vay_tv.c)
list(TRANSFORM SEGACD_GAME_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${SEGACD_ENGINE_ROOT}" runtime)
# Battle fast-forward: sped-up sound collects the finished frames pushed to the DRC bridge (game/vay_ff.c).
target_link_options(VayRecomp PRIVATE "-Wl,--wrap=rab_push,--wrap=rab_try_push_prepared")
