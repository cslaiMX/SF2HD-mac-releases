cmake_minimum_required(VERSION 3.21)
set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64" CACHE STRING "Target architectures")
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.0 CACHE STRING "Minimum macOS")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/version.txt" SF2HD_VERSION)
string(STRIP "${SF2HD_VERSION}" SF2HD_VERSION)
project(SF2HD VERSION ${SF2HD_VERSION} LANGUAGES C CXX OBJCXX)
if(APPLE)
  # Do not leak the build machine's absolute paths through __FILE__.
  add_compile_options("-fmacro-prefix-map=${CMAKE_BINARY_DIR}=."
    "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}=.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(base "${CMAKE_SOURCE_DIR}/upstream/fightcade-fbneo")
set(overlay "${CMAKE_SOURCE_DIR}/upstream/sf2hd-1.0.6/SF2HD/licencias/fbneo/cambios/archivos")
set(stage "${CMAKE_BINARY_DIR}/fbneo")
set(src "${stage}/src")
set(cps burn/drv/capcom)
set(fbneo
  burn/burn.cpp burn/debug_track.cpp burn/burn_memory.cpp burn/load.cpp burn/burn_sound.cpp
  burn/burn_sound_c.cpp burn/timer.cpp burn/cheat.cpp burn/hiscore.cpp
  burn/devices/joyprocess.cpp burn/devices/eeprom.cpp burn/devices/timekpr.cpp
  burn/snd/burn_ym2151.cpp burn/snd/ym2151.c burn/snd/msm6295.cpp
  cpu/m68000_intf.cpp cpu/m68k/m68kcpu.c cpu/z80_intf.cpp cpu/z80/z80.cpp
  cpu/z80/z80daisy.cpp cpu/z80/z80ctc.cpp cpu/z80/z80pio.cpp
  burner/ioapi.c burner/unzip.c)
foreach(name IN ITEMS d_cps1 cps cps_config cps_draw cps_mem cps_obj cps_pal cps_run
    cps_rw cps_scr cpsr cpsrd cpst ctv ps ps_m ps_z qs qs_c qs_z kabuki)
  list(APPEND fbneo ${cps}/${name}.cpp)
endforeach()
set(copy_sources ${fbneo} ${cps}/ctv_make.cpp cpu/m68k/m68kmake.c cpu/m68k/m68k_in.c cpu/m68k/m68kfpu.c)
foreach(root IN ITEMS "${base}" "${overlay}")
  file(GLOB_RECURSE headers RELATIVE "${root}/src" CONFIGURE_DEPENDS
    "${root}/src/burn/*.h" "${root}/src/cpu/*.h" "${root}/src/burner/*.h"
    "${root}/src/sf2hd/core/*.h" "${root}/src/sf2hd/sf2hd_music.h")
  foreach(path IN LISTS headers copy_sources)
    if(EXISTS "${root}/src/${path}")
      configure_file("${root}/src/${path}" "${src}/${path}" COPYONLY)
    endif()
  endforeach()
endforeach()
configure_file("${overlay}/src/sf2hd/core/sf2hd_core.cpp" "${src}/sf2hd/core/sf2hd_core.cpp" COPYONLY)
configure_file("${overlay}/src/sf2hd/sf2hd_light_gpu.h" "${src}/sf2hd/sf2hd_light_gpu.h" COPYONLY)
configure_file("${base}/src/license.txt" "${CMAKE_BINARY_DIR}/FBNeo-license.txt" COPYONLY)
include(patches/port.cmake)

set(generated "${stage}/generated")
file(MAKE_DIRECTORY "${generated}")
add_executable(m68kmake "${src}/cpu/m68k/m68kmake.c")
add_executable(ctv_make "${src}/${cps}/ctv_make.cpp")
set_target_properties(m68kmake ctv_make PROPERTIES OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")
set(m68kmake m68kmake)
set(ctv_make ctv_make)
add_custom_command(OUTPUT "${generated}/m68kops.c" "${generated}/m68kops.h"
  COMMAND "${m68kmake}" "${generated}/" "${src}/cpu/m68k/m68k_in.c"
  DEPENDS "${m68kmake}" "${src}/cpu/m68k/m68k_in.c" VERBATIM)
add_custom_command(OUTPUT "${generated}/ctv.h"
  COMMAND "${ctv_make}" > "${generated}/ctv.h" DEPENDS "${ctv_make}" VERBATIM)
list(TRANSFORM fbneo PREPEND "${src}/")
add_library(fbneo STATIC ${fbneo} "${generated}/ctv.h" "${generated}/m68kops.c")
target_include_directories(fbneo PUBLIC "${src}/${cps}" "${src}/burn" "${src}/burn/devices"
  "${src}/burn/snd" "${src}/cpu" "${src}/cpu/m68k" "${src}/burner/macos"
  "${src}/burner" "${generated}")
target_compile_definitions(fbneo PUBLIC BUILD_MACOS BUILD_M68K LSB_FIRST USE_FILE32API
  __fastcall= __cdecl=)
target_compile_options(fbneo PRIVATE -Wno-write-strings -Wno-deprecated-declarations
  -Wno-constant-conversion -Wno-logical-op-parentheses -fno-strict-aliasing -fwrapv)
target_link_libraries(fbneo PUBLIC z)

add_library(compositor STATIC "${src}/sf2hd/core/sf2hd_core.cpp")
target_include_directories(compositor PUBLIC "${src}/sf2hd/core" PRIVATE compat)
target_compile_options(compositor PRIVATE "-D__declspec(x)=__attribute__((x))")
add_library(library STATIC src/app/library.cpp)
target_include_directories(library PUBLIC src/app PRIVATE "${src}/burner")
target_link_libraries(library PRIVATE fbneo)
add_library(engine STATIC src/engine/engine.cpp src/engine/snapshot.cpp src/engine/presentation.cpp
  src/engine/music.cpp src/engine/training.cpp src/engine/moves.cpp src/render/light.cpp src/render/maps.cpp)
target_include_directories(engine PUBLIC src/engine src/render "${src}/sf2hd")
target_link_libraries(engine PRIVATE fbneo PUBLIC compositor "-framework AudioToolbox" "-framework CoreFoundation")
file(GLOB custom_icon CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/local/AppIcon.png")
set(sf2hd_program_sources
  src/app/main.cpp src/app/input.cpp src/app/headless.cpp src/app/window.mm
  src/app/playback.cpp src/app/png.cpp src/app/screenshots.mm src/app/settings.cpp src/app/settings_window.mm
  src/app/training_text.cpp)
add_executable(sf2hd-mac ${sf2hd_program_sources} src/app/cli_main.cpp)
add_executable(sf2hd-app ${sf2hd_program_sources} src/app/app_main.mm src/app/app_setup.mm)
foreach(target IN ITEMS sf2hd-mac sf2hd-app)
  target_compile_definitions(${target} PRIVATE SF2HD_VERSION="${PROJECT_VERSION}")
  target_link_libraries(${target} PRIVATE engine library
    "-framework ImageIO" "-framework CoreGraphics" "-framework CoreFoundation" "-framework Foundation"
    "-framework AppKit" "-framework Metal" "-framework QuartzCore" "-framework GameController"
    "-framework AudioToolbox" "-framework Carbon" "-framework UniformTypeIdentifiers")
  target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_options(${target} PRIVATE -Wl,-dead_strip)
endforeach()
add_custom_target(SF2HD.app
  COMMAND zsh "${CMAKE_SOURCE_DIR}/tools/make-app.sh" "$<TARGET_FILE:sf2hd-app>" "${CMAKE_BINARY_DIR}/SF2HD.app"
  DEPENDS sf2hd-app sf2hd-mac "${CMAKE_SOURCE_DIR}/tools/make-app.sh"
    "${CMAKE_SOURCE_DIR}/tools/make_icon.cpp" "${CMAKE_SOURCE_DIR}/version.txt" ${custom_icon}
  COMMENT "Package and ad-hoc sign SF2HD.app"
  VERBATIM)
add_executable(music-test EXCLUDE_FROM_ALL tests/music.cpp)
target_link_libraries(music-test PRIVATE engine)
target_link_options(music-test PRIVATE -Wl,-dead_strip)
add_executable(moves-test EXCLUDE_FROM_ALL tests/moves.cpp)
target_link_libraries(moves-test PRIVATE engine)
target_link_options(moves-test PRIVATE -Wl,-dead_strip)
target_compile_definitions(moves-test PRIVATE NDEBUG)
add_executable(training-test EXCLUDE_FROM_ALL tests/training.cpp src/app/input.cpp)
target_include_directories(training-test PRIVATE src/app)
target_link_libraries(training-test PRIVATE engine)
target_link_options(training-test PRIVATE -Wl,-dead_strip)
add_executable(light-frame EXCLUDE_FROM_ALL tests/light_frame.cpp src/app/png.cpp src/app/input.cpp)
target_include_directories(light-frame PRIVATE src/app)
target_link_libraries(light-frame PRIVATE engine "-framework ImageIO" "-framework CoreGraphics" "-framework CoreFoundation")
target_link_options(light-frame PRIVATE -Wl,-dead_strip)
add_executable(png-test EXCLUDE_FROM_ALL tests/png.cpp src/app/png.cpp)
target_include_directories(png-test PRIVATE src/app)
target_link_libraries(png-test PRIVATE engine "-framework ImageIO" "-framework CoreGraphics" "-framework CoreFoundation")
target_link_options(png-test PRIVATE -Wl,-dead_strip)
add_executable(light-math EXCLUDE_FROM_ALL tests/light_math.cpp)
target_include_directories(light-math PRIVATE src/render)
add_executable(settings-test EXCLUDE_FROM_ALL tests/settings.cpp src/app/settings.cpp)
target_include_directories(settings-test PRIVATE src/app src/engine)
target_compile_definitions(settings-test PRIVATE NDEBUG)
add_executable(training-text-test EXCLUDE_FROM_ALL tests/training_text.cpp src/app/training_text.cpp src/app/settings.cpp)
target_include_directories(training-text-test PRIVATE src/app src/engine src/render "${src}/sf2hd/core")
target_compile_definitions(training-text-test PRIVATE NDEBUG)
add_executable(library-test EXCLUDE_FROM_ALL tests/library.cpp)
target_link_libraries(library-test PRIVATE library fbneo)
target_include_directories(library-test PRIVATE src/app)
target_compile_definitions(library-test PRIVATE NDEBUG)
set(apps sf2hd-mac sf2hd-app)

# Embed the same source compiled by xcrun without depending on a working directory.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/render/light.metal src/render/guile.metal src/render/bison.metal src/render/particles.metal src/render/light_math.h)
file(READ src/render/light.metal LIGHT_SOURCE)
file(READ src/render/guile.metal GUILE_SOURCE)
file(READ src/render/bison.metal BISON_SOURCE)
file(READ src/render/particles.metal PARTICLES_SOURCE)
file(READ src/render/light_math.h LIGHT_MATH)
string(REPLACE "#include \"light_math.h\"" "${LIGHT_MATH}" LIGHT_SOURCE "${LIGHT_SOURCE}")
string(REPLACE "#include \"light_math.h\"" "${LIGHT_MATH}" GUILE_SOURCE "${GUILE_SOURCE}")
string(REPLACE "#include \"light_math.h\"" "${LIGHT_MATH}" BISON_SOURCE "${BISON_SOURCE}")
string(REPLACE "#include \"light_math.h\"" "${LIGHT_MATH}" PARTICLES_SOURCE "${PARTICLES_SOURCE}")
configure_file(src/render/light_source.h.in "${generated}/light_source.h" @ONLY)
foreach(target IN LISTS apps)
  target_sources(${target} PRIVATE src/render/metal.mm)
  target_include_directories(${target} PRIVATE "${generated}")
endforeach()
