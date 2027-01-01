# TASK-02B: use the author's CPS1 audio files with the replacement music hooks
# (ym2151.c, msm6295.cpp, ps_m.cpp, ps_z.cpp, cps_run.cpp come from the overlay).
# The hook target is src/engine/music.cpp, which needs the author's track tables.
foreach(name IN ITEMS sf2hd_music_tracks.inc sf2hd_music_hashes.inc)
  configure_file("${overlay}/src/sf2hd/${name}" "${src}/sf2hd/${name}" COPYONLY)
endforeach()
# TASK-02A3: bit-exact optimized CPU painter (leaves upstream/ untouched).
configure_file("${CMAKE_SOURCE_DIR}/patches/sf2hd_paint_cpu.h"
  "${src}/sf2hd/core/sf2hd_paint_cpu.h" COPYONLY)
# Standalone build has no Lua observer on the 68K memory hot path.
set(m68k "${src}/cpu/m68000_intf.cpp")
file(READ "${m68k}" code)
string(REGEX REPLACE "(void )?CallRegisteredLuaMemHook\\([^\n]*\\);" "" code "${code}")
file(WRITE "${m68k}" "${code}")
file(WRITE "${src}/burn/driverlist.h"
  "extern BurnDriver BurnDrvCpsSf2ce;\nstatic BurnDriver* pDriver[] = { &BurnDrvCpsSf2ce };\n")
