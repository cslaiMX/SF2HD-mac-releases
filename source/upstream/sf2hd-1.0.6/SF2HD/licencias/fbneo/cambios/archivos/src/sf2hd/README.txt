SF2HD - optional HD presentation for Street Fighter II' Champion Edition (sf2ce)
==============================================================================

Unofficial, non-commercial modification of FightcadeFBNeo, distributed under the
FinalBurn Neo licence (src/license.txt), which applies unchanged. No ROMs and no
artwork are included. Not affiliated with or endorsed by Fightcade or the FBNeo team.

What it does
  When enabled and an art pack is present, the 384x224 image of sf2ce is replaced
  ON THE LOCAL DISPLAY ONLY by a 1536x896 image in which recognised sprites are
  drawn with high resolution artwork. Everything that is not recognised with
  certainty is shown exactly as the original.

  The music of the game may be replaced on the local speakers by MP3 files (sf2hd/musica; "music_online" in sf2hd.ini).

What it does not do
  - It does not change emulation, inputs, timing, savestates (BurnAreaScan),
    NET_VERSION, GGPO, match detection or reporting.
  - It keeps no state between frames; re-simulated (rollback) frames are not drawn.
    The standing-guard in-betweens (x2) are chosen from the frame being drawn only:
    animation pointer and tick counter read from work RAM plus the guard drawing
    recognised in the sprite list (src/sf2hd/core/sf2hd_guard.h). Nothing is remembered.
  - It shows no information that the original image does not show.
  - Ranked sessions: controlled by "allow_ranked" in sf2hd/sf2hd.ini (1 = HD on, the value in this package; 0 = off).

Files
  src/sf2hd/core/            emulator independent compositor (no FBNeo/Win32 types)
  src/sf2hd/sf2hd_fbneo.cpp  FBNeo adapter (reads the frame, never writes to it)
  Hooks, all marked "SF2HD":
    src/burn/drv/capcom/cps_draw.cpp   Sf2hdFrameHook() call + plane renderer
    src/burn/drv/capcom/cps_obj.cpp    read access to the latched sprite list (and read-only
                                       copies of the two newer lists, for the guard phase)
    src/burn/drv/capcom/cps_pal.cpp    read access to the latched palette words
    src/intf/video/win32/vid_directx9.cpp  HD texture in the "DirectX9 Alt" blitter
    src/burner/win32/run.cpp           Alt+H toggle

Use
  Art pack:  sf2hd/combat/combat-manifest.json next to the executable (or
             SF2HD_COMBAT_PACK / "combat_pack=" in sf2hd/sf2hd.ini).
  Toggle:    Alt+H, or SF2HD_ENABLED=0 / "enabled=0" in sf2hd/sf2hd.ini.
  Packs:     several packs separated by ';' (actor packs, scene packs and scene
             object packs "sf2hd-prop-pack-v1"). "guard_interp=0" keeps the base
             guard pose (no in-betweens).
  Only the "DirectX9 Alt" video output shows the HD image; with any other blitter,
  without a pack, or with HD off, the output is the original one.

Phase-driven cycles, cropped canvases, per-fight art (patch 0006)
  - A pack may describe an animation cycle (standing guard, walk forward, walk back) as N HD
    frames plus a "tick of the cycle -> frame" table. The tick is derived from the frame being
    drawn only (src/sf2hd/core/sf2hd_cycle.h: the animation pointer and tick counter in work
    RAM, the ROM script table carried by the pack, and the original drawing recognised in the
    sprite list). If they do not agree the normal art of that drawing is shown in that same
    frame. Nothing is carried over from earlier frames.
  - Textures may be stored cropped to their alpha box ("crop" / "canvas" in the pack).
  - "preload=fight" (default): only the art of the two fighters and of the stage of the current
    match is kept decoded. Which ones is read from work RAM at the VS screen; decoding runs on a
    separate, below-normal-priority thread and the previous match's art is released. This is a
    cache of image data: it decides what can be PAINTED, never what is emulated; while art is
    pending the original image is shown. "preload=all" restores the old behaviour (everything at
    start). The log (sf2hd/sf2hd.log) reports decoded megabytes per pack.

Screen regions outside combat: character select, VS screen, world map (patch 0007)
  - A scene pack ("sf2hd-scene-pack-v2") may declare "context": "any": its regions are recognised
    in any screen, by content only (every tilemap cell of the piece, its palette rows, all four
    layers present and the layer of the piece enabled). No work RAM is consulted for them. A piece
    that does not match exactly is shown as the original.
  - "always": true keeps the art of such a pack decoded at all times (it is small and the select
    screen comes before the fighters are known); it is not part of the per-fight loading.
  - Per region: "flip_x" (the P2 portrait is the exact mirror of the P1 one: one texture serves both
    sides), "clip" + "canvas_origin" (a window of a larger canvas: the select portrait is a window
    of the VS portrait) and "palette_follow" (the game fades these screens by lowering the CPS1
    brightness nibble of every palette entry; the reference palette is accepted at any uniform
    brightness level and the art is darkened with the hardware formula; any other palette change
    falls back to the original for that frame).
  - Everything the game draws on higher layers (flags, cursors, plane, names, VS logo) stays
    original and is composed on top in the normal layer order. Nothing is kept between frames.

Patch 0008 changes this file only (no code).

Fades and fight-start loading (patch 0009)
  - Every palette signature (fighters, scene regions, scene objects) is also accepted when the
    game is fading: same 12-bit RGB in every entry and one uniform CPS1 brightness nibble. The art
    is then darkened with the hardware formula (channel * (15 + 2 * level) / 45). Measured: every
    fight starts with a 29-frame fade-in during which nothing matched before, so the original image
    was shown. Any other palette change still falls back to the original.
  - Per-fight art starts loading as soon as both players have confirmed their character on the
    select screen (work RAM 0xFF8673 / 0xFF8973 = 1, measured), not only at the VS screen; up to
    three below-normal-priority loader threads; stage textures first. Art shared with the previous
    fight is kept. Presentation only: nothing emulated depends on it.

HD contact shadows (patch 0011)
  - A scene object pack may declare "shadows" (palette row + pens of the stage's fighter shadow,
    alpha, scale, colour). The fighter shadow is drawn by the game as a run of consecutive sprite
    entries of that palette row on one line (the tiles change per character and state). The core
    groups those entries, measures the box of their opaque pixels in the native plane and draws a
    soft HD ellipse fitted to that box instead (at the brightness of the frame). Nothing is kept
    between frames; if the palette or the context does not match, the original shadow is drawn.

Alternate colour (patches 0013 and 0014)
  - An actor or scene object pack with "color_variant": "alt" carries the art tinted to the
    alternate costume (picked with Start on the select screen, and always for P2 in a mirror
    match). Recognition already chooses by effective palette, so nothing else changes in matching.
  - Per-fight residency: alternate art is loaded only if a player of that character uses the
    alternate colour, and the default art only if a player uses the normal colour (work RAM
    0xFF8672 / 0xFF8972 = 1 for the alternate colour, set when the choice is confirmed; measured).
  - Mirror match with art for both colours: each player's search finds two drawings with no sprite
    entry in common (its own and the opponent's, other palette). It keeps the one nearest to that
    player's on-screen anchor (word 0xFF83C4 / 0xFF86C4 minus the camera word 0xFF8BC4). Stateless.

Character effects (patch 0015)
  - A scene object pack may be "context": "any" with "character": id. It is then not tied to a
    stage scene: it is recognised on any stage and its textures load with that character. Props may
    use "palette_row": "any" (each entry's own row; P1 and P2 use different rows) and
    "reference_flip_y" (projectile phases alternate the vertical flip). Used for Guile's Sonic Boom
    and the dark silhouettes of Blanka's Electricity.

Contact shadows, one per fighter (patch 0017)
  - A fighter's shadow is a strip of consecutive 16 px pieces in one direction; a piece that does not continue the
    strip starts another shadow, so two fighters standing close keep two shadows (before, they were drawn as one wide
    ellipse between them). Optional "edge_pct" in a shadow definition: solid inside with a soft rim of that width
    (percent of the radius); without it the previous (1-d^2)^1.6 profile is kept.
  - When dumping (SF2HD_DUMP_DIR), shadows.txt lists each actor's signature origin and the boxes of the shadows drawn.

Several cycles per drawing, end-of-round fades, CPU art, block scene objects (patch 0019)
  - A pose whose signature equals an earlier pose of the same character keeps that pose's cycles as alternatives; when its
    own cycle has no valid phase this frame the alternatives are tried (one drawing in guard and walk, or walking both ways).
  - Fight context also in modes 0x0C, 0x0E and 0x10: the HD art stays during KO and the end-of-round fade, dimmed with the
    palette, instead of falling back to the original for ~40 frames.
  - The default art of the fighters is always resident (the CPU side keeps the alternate-colour flag at 1 without using it).
  - Scene objects accept OBJ block entries (2x1, 1x2, 2x2 tiles). Dumps also write objs.txt (OBJ list + RAM context).

Precomputed catalog and additional screens (patch 0021, V20)
  - Optional catalog=sf2hd/catalog-v20.bin embeds the exact manifest list, immutable JSON and PNG dimensions. Startup
    checks the list; mismatches fall back to the existing loader. Character/stage metadata is registered when the current
    fight is confirmed; the existing workers decode its art. Rebuild after package changes with:
      python -I tools/h20_catalog.py <emulator-copy>
    The archive is generated while packaging, not by scanning all PNG files during each launch. Art budget: 640 MiB.
  - Scene regions accept ram_context="postfight"|"continue"|"gameover" and desaturate=0..255. Exact cells and palette
    variants select the current drawing and grayscale step; grayscale mixes RGB with integer luminance (77R+150G+29B)/256.
    All decisions use the current frame, with no animation timer or writes to RAM, input or audio.
  - Screen props (context any, without character) can use group_signatures, scale_group and group_y. Ordered OBJ groups
    and their current bounding box position/scale the master logo. group_match recognizes repeated glyph groups without
    scaling. Native signatures and palette control blinking and fades.
  - Existing 7z reader enabled for the external archive; compact file indices correctly skip directory entries. ZIP unchanged.
  - Per-frame dump diagnostics add screen-palette.txt for Game Over (actual logical palette, selected grayscale and scroll).
    stats.txt remains a periodic snapshot every 120 composed frames; Lua exit may leave the last partial interval unsaved.
  - Delivery validation preserves and documents seven cycle discrepancies reproduced in V19 with identical inputs/RAM.
    Ryu P1 versus Honda CPU also keeps Honda native (reason 5), exactly as V19; the full CPU-HD assertion failed.
    See entrega-hd-v20/INFORME-V20.txt for these inherited limits, measurements and all test/video evidence.
