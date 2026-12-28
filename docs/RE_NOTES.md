# Heavy Gear: reverse-engineering notes

The reference is **Heavy Gear 1.2** (the 1.0 disc plus Activision's 1.2 patch): `HG.EXE`, `HGSHELL.DLL`, `HGSIM.DLL`
(all built 1998-07-23) and the renderer plugins in `PLUGIN\`. Addresses are virtual addresses in those files (DLL base
0x10000000, EXE base 0x400000). Every value the port uses is traced here or in a source comment, and marked INFERRED where it
isn't.

"MW2" refers to what the MechWarrior 2 port found in MW2.EXE / MW2SHELL.EXE (DOS), the 3D editions' MW2.DLL and the
Titanium edition's mercsw.dll. That code was only compared against; no MW2 code or binary is used here.

## Lineage

- `HGSIM.DLL` carries MW2's revision tags: `Project File $Name: RELEASE10F ... PREWIN95 ... MERCS7C ... MERCS1B
  MERCSPREALPHA GBL_RELA REL_11 CODE_REL_A BETA_PATCH $`, and source paths `C:\projx\Code\sim\...` and `C:\hg\Mem\...`.
- `HG.INI`'s `[SystemError]` table is MW2's (e.g. "digpak driver is outdated", "error loading mech-spec").
- MW2's sim-team easter-egg page is still inside the sim.
- Closest MW2 relative: the Titanium edition (1998, Windows, `mercsw.dll` + `plugin\*.dll`). Its TEX format, its
  SKYGND.PAR style and its plugin renderer interface are the same family.

## Program structure (HG.EXE)

- 0x402710 WinMain body:
  1. Deletes `nmsave.cfg` and `hgprm.cfg`.
  2. Checks for an 8-bit-or-better desktop and that no second instance is running.
  3. Loads `ANET2.DLL` and creates a 640 x 480 window.
  4. Loops: shell, then sim, then shell.
- 0x402620 runs the shell: `LoadLibrary("HGSHELL.DLL")`, `ShellMain(hModule, 0, name, flags, hwnd)`, starting with
  `"intro"`.
- The shell writes `hgprm.cfg`, a 0x344-byte parameter block. HG.EXE reads it and hands it to the sim.
- 0x402580 runs the sim: `LoadLibrary("HGSIM.DLL")`, `SimMain(...)`. It returns to the shell when the mission ends.
- MW2 comparison: the DOS MW2 ran MW2SHELL.EXE and MW2.EXE as separate programs from a batch loop. The DLL split here is the
  Windows form of the same handoff.

## Resource archive (HEAVYG.MAP / HEAVYG.PRJ) - src/hgprj.c

- HGSIM `sysfile.c` 0x100a4a91 reads the map:
  - u32 entry count, then the type list (tag + hash size), the PMA list and the codec DLL names.
  - Then 20-byte entries: name[8], type[4], offset, 4 unused bytes.
- The codecs are loaded by name (0x100a4980) and called through their `Uncompress` export: `pkware.dll` is method 1
  (PKWARE DCL implode) and `zlib.dll` is method 2.
- PRJ record: char src[12], u16 method, u32 size, u32 packed.
- Language variants are their own types: the extension plus the language letter (`WAVX`, `PCXX` for English). The letter
  comes from `lang.ini` (0x100a21be); the default is `X`.
- File lookup, `syscache.c` 0x100a2bc9. Each step tries the language variant first:
  1. `Patch\name.EXTL`
  2. `Patch\name.EXT`
  3. `name.EXTL` in the game folder
  4. `name.EXT` in the game folder
  5. The archive, type `EXTL` then type `EXT` (0x100a4779)
- MW2 comparison: MW2's MW2.PRJ was a single file with "PROJ"/"DDIT"/"INDX"/"SYMB" blocks and checksummed records, and
  had no compression. The HG format is new.

## Models (WTB, "WTBO") - src/wtb.c

Parser: 0x100c5e73, called through 0x100c5e01.

- Header:
  - `+0x00` "WTBO"
  - `+0x04` i32 checksum
  - `+0x08` name[16]. Stored negated when the first byte is above 0x80 (un-negated on load, as MW2).
  - `+0x18` i16 vertex count
  - `+0x1a` i16 polygon count
  - `+0x1c` u16 flags. `& 0xcfff`: 1 or 2 select two lighting modes. 0x2000 is set on multi-object records.
- Vertex, 44 bytes: float x, y, z; double normal[3] (stored negated); float u, v.
- Polygon, 0x38 bytes (n <= 4) or 0x3e bytes (n 5-7):
  - char material[16]: a label, resolved through the TLT tables below
  - `+0x10` u16 (enters the checksum)
  - `+0x13` .. `+0x15` RGB, written for material type 4
  - `+0x16` double normal[3] (negated)
  - `+0x2e` u16 n
  - `+0x30` u16 idx[4 or 7]
- Records hold one or more objects back to back.
- 10,300 of the 10,345 archive models use the HG layout. The other 45 (`TL1MBA*`, flag 2) use the MW2 DOS layout
  with 16-byte integer vertices and 12-byte polygons. `M27_GRND` references those tiles, while the shipped scenario
  `M27_SCN1` includes `M26_GRND`. The campaign loads all 81 tiles from the latter.
- MW2 comparison: same WTBO header. MW2 DOS used i32 vertices and colour-index polygons. MW2's 3D editions used i32 vertices
  plus double normals and u16 texel coords. HG moves to float positions and float UVs, and names a material per polygon
  instead of a colour index.

## Materials: TLT / MLT

- A polygon's label is upper-cased (0x100ea690) and matched against a TLT entry's label.
- TLT (texture lookup) entry, 72 bytes, count at `+0x28`, entries from `+0x2c`: char key[32], char label[32], i32 slot
  (-1 until loaded), u32 (the cached material).
- The TLT key finds the MLT entry. MLT (material lookup) entry, 96 bytes, same header:
  - char key[32]
  - char name[32]: **the texture actually loaded** (0x100bef4c compares `+0x20` against the loaded texture names)
  - u32 type `+0x40`, u32 `+0x44`, u32 `+0x48`
  - type 3 only: first frame `+0x4c`, last frame `+0x50`, rate divisor `+0x54`
  - RGB at `+0x5d..0x5f`
- Type 3 is an animated sequence. 0x100bef4c loads `name` + frame number (zero-padded below 10) for every frame, at rate
  0xb5 / `+0x54`.
- Open ground: polygon labels "Solid Sand" / "Solid Rock" -> keys SOLIDONE / SOLIDTWO -> textures T1SANDRD / T1ROCKRD (in
  mission 1). The edge and corner labels (sand-to-rock transition textures) are types 8-11 by
  direction, like the solid ones (below). The loader also remembers the Solid Rock / Solid Sand texture slots (0x1010504c / 0x10105050).
- Type picks the polygon's draw mode (0x100c5e73 switch): 0/1/4 flat or Gouraud, 2/5/6/7 textured, 3, and 8-11 the
  ground kinds 0xb000-0xe000. Every mission 1 terrain material is one of them (the solid sand and rock too; the edges
  and corners use 8-11 by direction). They are drawn opaque: the render switch (0x1008bd80) sends them to 0x100012c5
  with its "ground" flag, which calls I76DRAW's Render mode 1 (0x10001ca0, a rasterizer without the colour key).
  The kind only flags a triangle's split (0x100c5e73: bit 0 of the polygon record's `+8`).
- A mission's `xxx_TABL` BWD lists its TLT / MLT files in TLUT / MLUT chunks (`ffff name[10]`).

## Textures

- TEX (hardware renderers): "1.22", u16 type, u16 w, u16 h, u16 n, n x 4-byte palette (B, G, R, A), w*h indices. All 2,255
  files check, archive and patch alike. Sizes: 64x64 (1,651), 256x256 (305), 128x128 (189, mostly patch 1.2 upgrades) and
  32x32. Types: 0 (1,936), 3 (317), 1 (2). This is the Titanium edition's format. DX5DRAW makes a 4444 surface of it
  when the texture's `+0x18` is 1 (hardware): alpha = 15 - (A >> 4) and each colour is its high nibble
  (0x10005a29). Render mode 8 blends SRCALPHA / INVSRCALPHA. Every type-0 file's A is 0 (opaque).
  The port expands the four channels to 8-bit before filtering the same texels on CPU and GPU.
- XEL (software renderer): u16 w, u16 h, w*h palette indices. The DOS-style CEL.
- PCX: RLE shell art, mostly indexed with some three-plane RGB records including the base B20UNDER.

## Missions (BWD)

- Same container as MW2: "BWD\0", u32 size, u32, then chunks (tag[4], u32 size including the 8-byte header). Rev "1.22".
- INCL in HG names its target only: `u16 0xffff, char name[10]`. MW2 used a PRJ resource id, with 0xfffe for files on
  disk.
- A mission is xxx_SCN1, which includes:
  - xxx_TABL: TLUT/MLUT
  - xxx_ART1: PLNT, PALG, CLIM, LITE, INIT, VIEW (view distance 50000), HRZM, HTXT, LTBL
  - GEARSHT1
  - xxx_GRND: ground tiles as OBJ chunks
  - xxx_OBJ1: objects (BTAG/BLKX/BLK/OBJ/ENDB/ETAG, GT, TSK)
  - USERSTAR, FORMATNS
  - plus NAVP, GPS (gear placements: gear name, AI file), MUSI, CAMO, STAR
- OBJ is 60 bytes in HG (52 in MW2):
  - i16 index, i16 parent (-2 at the top level), i16
  - i32 scale[3] (1 = unit)
  - i32 rot[3]: 16.16 fixed **degrees** (0x5a0000 = 90)
  - i32 offset[3], 8 bytes
  - char model[10] at `+0x32`
  - u16 flags at `+0x2c` (the original's record `+0x34`, copied to the sim object's `+2` by 0x100c058b): 0x800 on
    every ground tile and some rocks (a shot striking it gets 0x400 and throws a spray, 0x100191d7); 0x10..0x80 others.
  The rest of the fields are from the data, confirmed on screen.
- BLKX / BLK / ENDB (0x100c1152, traced): BLKX gives the block's scale, turn (16.16 degrees) and position; BLK its
  box (x0, y0, z0, w, h, d). The block's matrix is T(centre) . T(pos) . R . T(-centre), nested by ENDB; an object
  inside is world = Mblock . Mobj (rotation 0x10051fb0 order 0: Ry . Rx . Rz). A parentless block object whose world y
  is below 0 is stood on the ground's height there (0x1009de8e, 0x10022591); "BOLD" boulders are also aligned to the
  ground's slope (not done).
- INCL at 0x100c2341 recurses into 0x100c1152 with the global block state intact. RANDLOC1 stages its BLKX
  at 0x1009d585 before including OBJECT01, whose BLK consumes that placement. The port shares this state
  through mission includes. Mixed-version LAN keeps the older client's per-file placement.
- Ground tiles (xxx_GRND) are OBJs in a plain BLK with their world coordinates in the model itself.
- Object models come as triples (`o_1tents`, `oa1tents`, `oc1tents`). Models whose name starts with 'o' load an **SDF**
  record of the same name (the type string at 0x10122d50 is "SDF", in the 0x100c1152 loader). The SDF holds up to 10 model
  names at `+0x0c + n*0x20`.
  - `o_` objects: the names are detail levels, with a float switch distance per level at `+0x14c + n*4` (o_1tents:
    o_2tents beyond 25,000). The first level's is 10 when there are more, 0 when there aren't (all 443 o-SDFs). The
    loader (0x1000361c) keeps the levels in a list sorted by distance; the draw (0x10090750) takes the last level whose
    distance times the view's detail scale (view +0xb8 = half width x zoom / (160 x detail), detail 0x101244f8 = 1, or 2
    for low detail; set in 0x100b8496) the object's depth reaches, and the first level when its distance is 0. The
    depth is the object's bounding-box centre along the view direction (0x10078797 / 0x100b899d: (centre - eye) .
    forward, the forward axis at 0x10152e98).
  - `oc` objects load the SDF's extra meshes (oC1..oC8) at 0x1009e0e0. For a child OBJ,
    0x1009e673 places each extra mesh under the same parent with the same local transform,
    and assigns model flags 0x50. The primary mesh is placed at 0x1009e7b6. The stock radio
    mast uses nine instances, including two independent pieces from the same WTB.
  - `oa` objects are the wrecks. Destroying a GT structure hides its original model and puts the
    wreck at its previous pose (0x1009d8f2 / 0x1009d97e). When a revealed child's GT flags
    include 0x8000, 0x1009dc4d gives the meshes to the flight pool through 0x1001ea38. The
    detached pieces expire from the pool and leave the wreck's base visible.
  - OBJ nodes: `oa1` is a root (`+4` = 7), `oc1` is its child (parent = oa1's index), `o_1` is a separate root (`+4` = 0).
- **TSK scene tasks** attach to the OBJ named by the local index before the first semicolon (0x100c3be3).
  - Type 0 turns the object each frame by its X, Y and Z rates times elapsed ticks divided by the period times 181
    (0x100116a1). 0x100955b7 applies Z × X × Y before its previous turn. The sine table rounds each half-angle
    to 1/512 of a quadrant (0x1006f3e6). Stock tasks drive wind turbines and mission 30’s scanners.
  - Type 1 takes up to 16 palette indices and updates each polygon with its own offset into the cycle
    (0x10011460). The index is written as a draw word shifted four bits and rendered unlit (0x10026b11).
    Mission 30’s scanner beams use indices 3 and 4 every three ticks, as observed in the running original.
  - Type 5 finds a named PTBL (0x1001204b). Its 64-byte name precedes up to 64 28-byte keys, with signed
    x/y/z, Euler angles and duration in ticks. Position interpolates linearly between keys and passes through
    a 0.3 × 181 tick lag. Facing follows the current key’s angles, with the segment bearing and vertical
    slope added by the `rotate` option. Mission 18’s landing ship and mission 21’s cable segments use these paths.
- Chunk types new to HG: HGXP, HGBT. The rest are MW2's.
- The BWD header's third word is the largest chunk size in the file: the chunk walker (0x1001d8a1) rejects a chunk bigger
  than it (error 0x2c), so a record with 0 there reads as empty.

### Navpoints, gear placements and objectives

- **BTAG** name[16] ... **ETAG** bracket a tagged block. The navpoint and gear-placement handlers pass the current tag on.
- **NAVP** (the NAVP branch of 0x100c1152, 0x100c3718-0x100c38fb): nav table at 0x107bc3a0, 0x54 bytes per nav, at most
  0x80 navs. Payload:
  - `+0x00` i32 x, y, z
  - `+0x0c` i32 heading, 16.16 fixed degrees (* 1/65536, 0x10103880)
  - `+0x10` i16, `+0x12` u16, `+0x14` i16, `+0x16` i16 group, `+0x18` u16 (* 100.0, 0x10103898)
  - `+0x1a` u16 type mask, widened by 0x100c1120 (any of 0x730 sets all of 0x730; any of 3 sets 3)
  - `+0x1c` name
  Each NAVP is registered on the objectives that name its BTAG (0x10066794, with the nav index | 0x100).
- **GPS** (92 bytes, the GPS branch of 0x100c1152 from 0x100c3f1f): `+4` group, `+5` 1 on a group's first record, `+6`
  role (0 = the player; the branch takes the player's group from that record), `+0x16` index, `+0x18` flags, `+0x1a`,
  `+0x1c` gear name[8], `+0x25` AI file[8], `+0x2e` type name ("Gear"), `+0x44` display name ("Hunter"). The shell's
  USERSTAR records are the same layout.
- **MTBL** (0x10066090): one per group (`+0` group). Objectives of 0x97 bytes from `+0x1e`. In objective k (at chunk
  `+0x26 + k * 0x97`): `+0` u32 mask, `+4` kind letter ('H' / 'V'), `+0x4a` tag name (what 0x10066794 matches against
  BTAG names, case-insensitively, with the masks meeting), message names at `+0x34` / `+0x3f`, text at `+0x57`.
  The registration also needs an objective state byte to be 7; its setter is not traced yet (objective 0 passes it in
  every mission tried).

## Player start (traced; checked against the running original)

- The shell writes the player's GPS record with group 0, leader 1, role 0, flags 0x4006 / 0x400 (HGSHELL 0x100ff1e6);
  wingmen get group 0, role 2, flags 0x4006 / 0x480.
- SimMain, after loading ("DoFirstObjtv", 0x1006fae1), calls 0x10066a68 for every group. If the group's objective 0
  has a registered navpoint (state `+0x128` count, `+0x12a` == 1 for a nav, `+0x129` its index), the group goes there:
  0x1004271a puts the leader on the nav's x, y, z facing the nav's heading, and the others at their formation slots
  (tables 0x107c95d0 / 0x107c95f0 / 0x107c9610, 0x74 bytes per group, by the vehicle's slot `+0x10`).
- Mission 1: group 0's objective 0 names WPPL00, whose NAVP is at (-26279, 0, 70690), heading 180. The running
  original has the player there with heading 180, and so do missions 2 (START-style tags), 5 and 10.
- Headings: 0 looks along +z, and the port's yaw is the engine's heading (v0.3's "engine = port - 90" was wrong: that
  frame showed vehicle 0, an infantry unit, because the test USERSTAR was rejected).
- The gear stands on the ground: its origin is 245.3 above the ground for the Hunter (gear block `+0x53c`, set by the
  GPS loader from the skeleton's node positions, 0x100c4b3a). MEASURED from the running original (ground 73.0, gear
  318.3), the skeleton maths not traced.

## The cockpit view

- The eyepoint struct is at 0x1011f908 (pointer 0x1011f9e8): x, y, z, heading, pitch, roll (degrees), zoom (`+0x18`),
  the LITE light (`+0x1c..+0x2a`), the view rectangle, near (`+0x3c`), far (`+0x40`), and the projection (`+0x84..`).
- Projection (0x100b8496): centre = the middle of the view rectangle; focal length x = half the view width * zoom,
  y = that * aspect (`+0x44`, 1.0). Unzoomed (1.0, 0x10110404) that is a 90-degree horizontal field of view.
  Near = half width * 0.5 + 1 (161 at 640 wide).
- Far = the VIEW chunk's distance * 2.5 (0x100c1152; 125000 in mission 1, 100000 in mission 10).
- The eye rides on the gear's skeleton. For the Hunter at rest it is 171.3 above the gear's origin and 48.3 ahead
  (MEASURED from the running original). On a slope the gear pitches with it (mission 10 starts pitched 3 degrees);
  the port doesn't do that yet.
- The engine's pitch is positive looking down.

## SKYGND.PAR

- The sim opens `skygnd.par` with a plain fopen in the game folder (0x1008ceab via 0x100db910), not through the archive
  lookup. So patch 1.2's game-folder SKYGND.PAR (15,737 bytes) is the one used, not the different copy in `Patch\`.
  Both are shipped in gamedata/patch12.

- Free-form `key=value` lines per mission (`mission=m01_ globalintensity=45 hardwareintensity=80 ...`), with a commented
  key list at the top (software and hardware values side by side). The parser is 0x1008ceab. Same style as Titanium's.

### The values (0x1008ceab)

- Every format field lands in a global.
- Hardware mode: the horizon is `hardwarehorizon`, with colours `skycolor[4]` (above) and `skycolor[5]` (below).
- Software mode: the horizon is `horizontexture`, with colours `skycolor[0]` and `skycolor[2]`.
- The rest of skycolor: `skycolor[1]` is the scrolling sky's alpha and `skycolor[3]` its tile rate (capped at 0x100).
- `hambient`, `l1`, `l2`, `gl` colours are clamped to 0..255. The `l1` / `l2` directions are normalized.

## Vertex lighting (HGSIM 0x1004bad6)

One function lights a polygon's vertices for every renderer. It keeps two results per vertex: a luma value L (the
software renderer's) and an RGB colour (the 3D renderers').

- Intensity (0x1009250c): i = clamp(dot(normal, light) / |light| * 128, -127, 127). The 128 is at 0x101035e8. A point
  light uses the vector from the vertex to the light.
- The **LITE** light (the ART record's LITE chunk: direction at `+8`, ambient `+0x14`, mode `+0x16`, shadedist
  `+0x18`; into the eyepoint `+0x1c..+0x2a` and 0x1011fa34). On unless its direction is 999999 x3 (0x10118190).
  j = i * intensity / 128, where the intensity is SKYGND's globalintensity in software, hardwareintensity in 3D,
  gintensity in Gouraud mode (0x1008ceab -> 0x1004b249, clamped 0..128). When j > 0, L += j and RGB += gl * j >> 7.
- L starts at the ambient: the LITE ambient in software, SKYGND's hardwareambient in 3D, gambient in Gouraud mode.
  RGB starts at `hambient`. The Direct3D setup copies `hardwareambient` at 0x1008d233 and 0x100b813d.
  At 0x1004b44a the original transforms the directional light into the posed model's space.
- `l1` and `l2` (SKYGND, normalized): j = i * 255 / 128; when j > 0, RGB += colour * j >> 7. They don't touch L.
- Point lights (0x10138d14 list) add to L and full white to RGB when in range.
- Each RGB channel is clamped to 0..255.
- In mission 1 the LITE light points along (1, 1, 0), the sun l1 straight up (0, 1, 0), the fill l2 along (-1, -1, 0).

### The software luma row

- Fog, when fogswitch is on (the software path clamps a negative fogswitch to 0): L += 128 - visibility * 128.
- Shadedist (the LITE `+0x18`, software only, replaces fog): beyond it, L -= 128 - shadedist / z * intensity.
- L is clamped to 0..128, then scaled by the polygon's draw word (0x10026610): row = L * p >> 10, p = 255 for textured
  kinds (0x2000, 0x5000-0x7000, 0xb000-0xe000) and the colour's low byte for flat ones. Rows are clamped to 4..31.
- The vertex intensity handed to the plugin is row << 3. I76DRAW scales it by 1/255 (Render 0x10003a70); its
  rasterizers index their 32-row table with (1 - that) * 7936 (31 * 256, 8.8 fixed point), interpolated across the
  polygon, the high byte picking the row. The sim hands that table over upside down (0x1000103f), so the TBL row
  reached is 31 - the index. The intensity's low three bits: the software branch of 0x100012c5 (0x1014a5e8 == 0)
  hands over row << 3 with them clear (the 3D branch: << 3 | 7), and I76DRAW's mode-2 rasterizer (0x10002650) rounds
  (1 - i / 255) * 7936 to nearest (the 1.5 x 2^52 trick, 0x1000f0d8) and takes the high byte of the 8.8 value, so
  row 18 reaches table row 18. A labelled table in an isolated retail mission confirmed that row 18 is used on
  mission 1's flat ground. The port now leaves the low bits clear in the Software look.
- I76DRAW's rasterizers skip texel index 255 (the colour key, e.g. 0x10002db5).
- Checked in the running original: flat ground in mission 1 has row 18 near the player and climbs with the fog to 31
  by 72,000 units; in mission 10 the ground beyond shadedist is at row 4.

## Fog (0x1004b93a)

- Visibility is 1 up to `density` Z, then falls linearly to 0 at the far distance (0x10152ed8: the eyepoint's far,
  VIEW * 2.5). The distance is the vertex's view depth (its `+8`). `density` Y applies to world height. The
  projection at 0x10091d9b copies the incoming vertex's world Y to the projected vertex's `+0x2c`.
- The 3D renderers fog toward `fogcolor`. The software renderer moves the luma row. At 0x1008d1f4, Software
  clamps negative `fogswitch` values to zero and hardware retains the signed value. The hardware path tests for nonzero.

## Horizon and sky (0x1008dff3)

Drawn first each frame, for both looks:
- The colour above the horizon line and below it: `skycolor[0]` / `[2]` in software, `[4]` / `[5]` in 3D (the
  SKYGND parser hands one pair or the other to the same globals, 0x1010e594 / 0x1010e598).
- A band of the horizon texture standing on the horizon line. The parser copies `horizontexture` (software) or
  `hardwarehorizon` (3D) into the same slot (0x1014b978). Its height is DAT_1011fa58: 36 in the file, scaled by the
  view transform (0x100763fb / 0x1007602d) - 128 at 640 x 480 in the running original, both looks. The band turns
  with the roll (0x10051940).
  - U from 1 - heading / 360 * 8 (0 when above 4), across `horizontile` units over the screen; V 0.01 .. 0.99.
  - Software: the vertices carry intensity 0x80 (table row 16, the identity row).
- **3D only, the cloud layer (0x1008da61):** a quad in world space around the eye (sin / cos by 0x1006f3e6):
  - near edge 500 / tan(45 - pitch) ahead and 500 above the eye; far edge 40000 ahead and 100 below the eye; both
    80000 wide. So the clouds reach the horizon.
  - The `skytexture` repeats every 40000 / `skycolor[3]` units (0x1011f8d0 / 0x1011f8c8). Texel coordinates are taken
    relative to the eye (snapped to whole periods), so the layer moves with the viewer.
  - It drifts along u and v by `skyspeed` / 46336 per tick (0x101035c4), wrapping at 256. A tick is 5 ms
    (0x1001fe62 sets the period, 0x1001fd80 counts timeGetTime in it).
  - The sim clears ordinary scene fog while preparing the cloud polygon. Its draw callback at 0x1008d663 supplies
    full visibility on the near edge and full fog on the far edge. DX5DRAW clips the projected polygon to the
    viewport and interpolates the visibility byte at the new edge (0x10001600). The port shades cloud strips
    along that curve. The original cloud pixels change with the fog RGB, including in infrared. Changing
    the fourth `fogcolor` field had no measurable effect on the gradient in mission 1.

## Palettes and luma tables

- COL: 256 x RGB, 6-bit VGA values. The mission ART record's PALG chunk lists 20 names x 16 bytes (slots
  0x10152920); the one used is the time of day's slot (table 0x10110060 = {4, 0, 4, 8}) for INIT `+0x10`, the
  starting time of day; PLNT `+0x14` is the day's length. Every mission resolves to newfog05.
- TBL (luma, the software renderer): 32 rows x 256 entries (8,192 bytes). Row 0 is all one colour (full fog); the
  rows run up through a near-identity row (16). LTBL in the ART record names the mission's (`m01fog01`).

## Renderer plugins (PLUGIN\*.DLL)

- Four plugins:
  - RENDDRAW: software
  - DX5DRAW: Direct3D 5
  - 3DFXGEAR: Glide
  - I76DRAW: Interstate '76's renderer
- Each exports CheckFunc, FirstDevice, GetFuncDesc, GetNumDevice, GetSocketCaps, LastDevice, (Lock/Unlock)Display,
  LostDeviceDisplay, PreloadTexture, (Refresh)Display, Render, RenderNoClip, RenderRefresh, RestoreDevice, SetLumaTable,
  SetState, SetTexturePalette, UpdateTexture.
- The sim loads them from `plugin\%s` (0x1002abc8). `DLLFILE.INI` names the default: `i76draw.dll`, `3DFXGEAR.DLL`.
- **RENDDRAW** is a 16-bit software renderer: it converts RGB555 textures to 565 (0x10003830), with a colour key.
- **I76DRAW** is the 8-bit one:
  - Its `SetLumaTable` (0x10004110) copies a 256 x 256 table (64 KB).
  - Its `Render` (0x10003a70) takes a per-vertex intensity byte, scaled by 1/255.
  - So the sim expands the 32-row TBL to 256 rows before handing it over. That expansion is next to trace.
  - `DLLFILE.INI` lists it first.
- The port's two looks:
  - **SOFTWARE**: I76DRAW's 8-bit path, with XEL texels through the luma table.
  - **3D**: the hardware plugins' path, with TEX textures, patch 1.2's textures and particles, and the RGB lights above.

## Weapons

- A gear's weapons come from its GDF (loader 0x1004c8c4): after the parts (0x438 bytes each, count at `+0x84`) come
  u32 version (1 / 2), a 0x3c-byte header (`+0x24` the equipment count) and the equipment records, 0x6c bytes each:
  i32 kind, i32 id, ....
- The gear builder (0x1004e6a0) makes a weapon slot of every record of kind 8..16, in order (the gear block has 8
  slots of 0x128 bytes at `+0xc51`, 0x1002bb2b). Slot `+4` weapon type = the i32 at 0x10101d98 + id * 12, `+0x20`
  ammunition = the i16 at 0x100eb862 + id * 0xaa, `+8` 1 (-1 for an empty type), `+0xc` the subkind.
- The sim's weapon table: 0x10119382 + type * 0xd6 holds the HUD icon name (`+0x10` the damaged icon), and
  0x100626b0 copies each type's short name ("LAC") in from a language lookup of English defaults.
- Checked in the running original: the Hunter (gdhuntea) has HG 6, LAC 240; the Jaguar (gfjaguar) HG 6, MAC 200,
  LRP32 32, APGL 6. `tools/ref/gen_gear_tables.py` regenerates src/gear_tables.h from HGSIM.DLL.

## HUD (0x10020d48, 0x10020fc0)

- 30 windows, set up per faction (North / South: the HN / HS shapes) and resolution (DAT_10188b44: 0 low, 1 high):
  - rectangles in a 320 x 200 layout, 0x1010b800 (4 sets x 30 x 20 bytes), scaled to the screen by the view transform;
  - hot spots, 0x1010c160 (4 x 30 x 8);
  - the shape names, 0x1010c520 (4 x 119 x 16 bytes: index 0 HNCOMPS0, 1 HNCOMPS1, 4 / 5 HNMSGBX0 / 1, 6 HNDAMGRD,
    7-13 the damage parts, 14 HNWEPNBX, 15-50 HNSPED00-35, 51 HNRPROJT ...);
  - fonts: SIMFNTLO (low) / SERPDEUS (high), 0x1010e2e0.
- At 640 x 480 (North, high), as the running original holds them: compass window 24 at (26, 0) - (232, 221), hot spot
  (94, 94), text at (165, 13); damage window 1 at (519, 0), hot spot (29, 7); weapon windows 3-10 at (523, 135 + 29k),
  hot spot (39, 4), text at (8, 10) / (8, 0); message windows 14 (244, 0) and 15 (244, 31); speed window 18 (0, 2).
- Compass (0x10055924): HNCOMPS1 (the ring, N up) turned clockwise by 360 - the heading about the hot spot, HNCOMPS0
  over it, then the reading 360 - heading (`%d`) in colour 0x0c. Waypoint / target markers and the radar contacts
  come from the nav and vehicle tables.
- Damage display (0x1009f290): HNDAMGRD at the window's corner, then the seven parts at the hot spot through a colour
  remap by damage: 0 -> table 5 (green, the parts' own colours), 1-7 -> 7, 8-14 -> 4 (red), 15 -> 8 (black). The
  software remap tables (0x107c1100, 256 bytes each) move the 8-colour HUD groups (0-7 red, 8-15 green, 16-23 blue,
  24-31) onto each other.
- Message box (0x100b26e6): HNMSGBX1 in window 15 at y DAT_1014cb04 (-195 closed, sliding to half that open), HNMSGBX0
  in window 14 (244, 0) - (517, 233), text position (11, 12). The text (0x100b1c8f): the player's group's first shown,
  open, mandatory objective: its label by the order byte (1 "Primary: ", 8 "Return: ", else "Secondary: "; the
  English defaults of the language lookups at 0x10120180..) in colour 4, then its text in 0x0c; over 20 characters
  (0x10123db8 by resolution) it breaks at the last space within 21 and goes on one line down from the same x.
  Matches the original pixel for pixel ("Primary: Destroy all Enemies" at mission 1's start).
- Speed (window 18, 0x100b336b -> 0x10041c28): HNSPED00, then HNSPEDnn for the *throttle* setting, (int)(control +8 x 11
  / (1/128)) = throttle x 22, 0..21 (skating uses the other set, 36.., 0..13); the readout "%3d" = |velocity| (units a
  tick, gear +0x548) x 6 x 1.38 in colour 0x0c (0x14 backing up) at the window's hot spot, the "Kph" string below.
- Damage display: level = 15 - (int)((internal x 0.5 + armor x 0.5) x 3 / zone +0x38), clamped 0..15, a 15 with
  internal points left reads 14; zone +0x38 = (int)((internal x 0.5 + armor x 0.5) / 5) as built (0x1004e6a0).
  Parts in order (0x10122d88): backpack 7, head 1, torso 2, right arm 3, left arm 4, right leg 5, left leg 6.
- Colour remaps (0x10053946, 256-byte tables at 0x107c1100): 0..3 move colours 0-7 onto groups 0..3 (+0, +8, +16,
  +24); 4..8 colours 8-15 onto groups 0..3 and 0; 9..12 colours 16-23; 13..16 colours 24-31; the rest of each table 0.
- Reticle (0x1005413c) at the aim point's projection (0x10055de4: the 150000 ray at the aim distance, projected):
  the selected slot ready: missiles (shot kinds 0x3e / 0x3f) HNRMISLE / HNRMISLK, lasers (0, 1, 2) HNRLASER /
  HNRLABSY, others HNRPROJT; the second when locked: a target, its distance within the weapon's +0x4c .. +0x50 and
  both angular offsets strictly under three degrees. The direct calculation starts at the vehicle’s origin and
  uses the torso twist and tilt (0x100215bf and 0x10054354). Guided weapons use the seeker lock (gear block +0x560
  bit 0x80). Unguided rockets use the missile pair in reverse order (0x10054231).
  Not ready: HNRPROBY (projectiles), HNRPROJT (missiles, lasers). Name table indices 51..62.
- Target (vehicle +0xec, 0x10055e60): in view, HNTARGT1..4 above / left / right / below its middle at the focal
  length x its standing height / its depth (at least 0x51f of the view height, or 10 pixels at 480 lines).
  Structures use the world-space model sphere (0x100562c5). Colour remap 0 / 1 / 2 by side (enemy, friend,
  neutral; 0x10042b07); out of view HOFFLEFT / RIGH / UPWD / DOWN at the edge, remap 9 / 10 / 11. Compass marker
  (0x10055924): HCMPSTGT (enemy) or HCMPSFRN turned to its bearing; the selected nav's HCMPSWPT likewise.
- Nav (vehicle +0x114, none at the start; INPUTW.MAP: N / Shift+N): in view HWAYPNT0..6 in turn (0x100545f7, remap 5,
  7 once visited) and the label "Way Point:<name>" (colour 0x1c) and "Range:" "%3.0fm" up to 1000 m, "%2.2fk"
  beyond (0x0f) in a box of 0x0c (0x10054ae9); out of view the label in window 20 (10, 445). 100 units a metre
  (0x10101204). Navs: the player's group's with NAVP +0x10 set; the name is NAVP +0x1c ("Echo").
- Radar (0x10087b59, mode 1 of the table at 0x1011f568): window 0 (44, 22) - (198, 166), a top-down view on the
  gear, heading up, 200000 units across the window's width; view lines at the view's half angle in colour 0x1c
  (0x10088be7); contacts (shapes from the mode's name table, 0x1011f110): the player's group's shown navs HRHNAVPN /
  HRHNAVPR visited (0x100889c9), vehicles HRHFRGPN / HRHENGPN / HRHNEGPN by side (0x100882b3), the target
  HRH??GPT / nav HRHNAVPT on top (0x100885f3). Enemies whose stealth beats the player's sensors show only within
  a range table (0x1011ef5d).
- Targeting keys (SIMx\INPUTW.MAP): T / Shift+T next / previous target, F friendly, Q the one under the reticle.
- F8 satellite map (0x10087b59 mode 4, 0x100784e0): a north-up orthographic view centered on the gear at the map's
  range in height. The range spans the original 4:3 viewport's width, and 0x10078928 divides the view coordinates
  by that scale without dividing by depth. The bounds check (0x10078797) covers from the map eye to y = 0 or
  the signed PLNT +0x30 height if it is below zero (0x10087ca8). The map skips the sky pass (0x10087d36).
  Its material callbacks close each polygon's outline (0x10089416 / 0x10089672 -> 0x1008bd80 mode 0xa000), on black.
  Terrain uses palette index 1. The index table at 0x1011f218 gives vehicles 0x0c / 0x04 / 0x14 and registered
  structures 0x0f / 0x07 / 0xf5 by friendly / hostile / neutral. The green BASE6X76 bearing at (6, 24) uses the
  engine's heading (128.0 in mission 24), and the yellow view lines follow it. The port extends the projection
  horizontally in wider viewports.
- Weapons (0x100b9e60): HNWEPNBX, the weapon's icon (by type, table 0x10119382, 0xd6 bytes per type) at the hot spot,
  the name and ammunition with the font.
- Shapes are drawn with their own offsets from the given point (0x100cb3b0 software, 0x100d0d79 3D). Font glyph bytes
  go through a 16-entry colour table that is the identity except entry 0x0e, the text colour (0x107ca800).

- The radar's enemies (0x100882b3 -> 0x10088182): k = the enemy's stealth (+0xbdf) - the player's sensors (+0xbe3),
  at most 4; with k >= 1 the contact shows only within distance / 100 <= {0, 750, 500, 300, 150}[k] (0x1011ef5d +
  k x 0x1d). The builder (0x1004e6a0) sums the sensors from the head record (0x1003e20c: the equipment's +0x10
  (0x100eb85e) plus each fitted option's) and the stealth from the head (0x1003e35d), the torso (0x1003d525, with a
  weight term 0x1003d306) and record 7 (0x1003d845): see "Gear design".

- DISPLAY_OBJECTIVES (command 0x59 toggles 0x1014cb00) draws in window 13 ((10, 100) - (260, 199) of the 320 x 200
  layout; 0x100b21ce): "MISSION OBJECTIVES" (colour 0x14, underlined), then the player's group's shown objectives of
  order 1, 2, 4, 0, 8 (order 0 never shows; not the radio ones; 0x100b15fb): "Primary: " / "Secondary: " / "Return: "
  in 0x14, the text in 0x0c after the width of "Secondary: " (wrapped at 32), the state right-aligned: "Complete"
  (0x17), "InComplete" (7), "In progress" (0x0c); then "Elapsed Time: " / "Time remaining: " hh:mm:ss.ss (181-tick
  seconds, 0x100b13bb) or "Completed at " / "Incompleted at " / "Out of time at " hh:mm:ss (0x100b143b).

## Shell (HGSHELL.DLL)

### Picture table (0x101ddd70) and screens

1,691 records of 41 bytes: name[9], ext[4] (PCX, SHP, SMK, AVI, LOC, TEX, BWD), i32 language (1: the art has a
language variant, PCXX), i32 parent (a record index; a screen's root is its own parent and is named Bnn"UNDER"), i32
kind (5 a picture; 1..4 a button's disabled / rest / highlighted / selected art, named stem + D / R / H / S; 0 an
area: a list's inner area, a selection bar, an animation), i32 x0, y0, x1, y1 (inclusive, relative to the parent).
src/shell_tables.h is generated from it (tools/ref/gen_shell_tables.py), with the font table (0x101ddab0: 10 x 41
bytes, F0E0607A, F0E0C0EB, F0E0607B, F0E0709C, FSERPNTL, SERPDEUT, FSERPNTS, SERPDEUS, INDUSTRI, DEVDDEUT), the
campaign table and the front lines.

Popups (FUN_10028f08: B19 "game description", B72 confirmation) are SHP roots placed at their kind-0 *LOC* record
((159, 163), (192, 152)); some records are their own parent by mistake (B19TINNR), so widgets take their rectangles
from the builders, as the original does.

### State machine (FUN_101377e4)

State n builds screen Bnn (0 main menu, 1 tour of duty, 3 barracks, 5 briefing, 6 debriefing, 7 gear editor, 0xe the
transition that plays a mission's cutscene then goes to var 2, 0xf the landship, 0x13 the new-game popup, 0x14 game
selection, 0x3e situation, 0x48 confirmation ...). A builder creates the screen (FUN_100277c5), its widgets and its
buttons (FUN_1000f68f / FUN_1000f7ce: action count, rectangle, the four pictures) and attaches actions to a button
(FUN_1000dbf4). The actions used so far (constructor: what its execute does):

| ctor | does |
| --- | --- |
| FUN_10014c29 (n) | go to state n (vtable +0x14) |
| FUN_10014cdf (v) | go to the state var v holds |
| FUN_10014e8f (n) | open state n as a popup (vtable +0x18) |
| FUN_10014f3b | close the popup (vtable +0x1c) |
| FUN_10015f82 (v, x) | var v = x (FUN_10029ca0) |
| FUN_100161a0 (v, s) | string var v = s |
| FUN_10016026 (v) | var v = the list's selection |
| FUN_100df6b3 | launch the mission (vtable +0xc) |
| FUN_100df62f | leave the game |
| FUN_100e8d0a (a, b, c) | go to a, b or c by the game's class (tour, story, multiplayer) |
| FUN_100e7fe4 (a, b, c) | the same; for the story it loads the briefing of stat 12 first |
| FUN_100e2421 (a, b) | stat 12 = var a (var b when a is 0x22) |
| FUN_100f0739 (a, s) | var a = stat 12; string var s = its scenario |
| FUN_100ea5b9 | the game list's selection becomes the current game |
| FUN_100181c5 (list, v) | var v = the list item's data (the mission number) |
| FUN_100ea492 | B19's accept: a new game named by the entry, of kind var 0x29 |
| FUN_100ffc4d (v) | load the briefing of campaign entry var v |

Variables: 0 the state after a mission (6), 1 the state to return to, 2 the state after the transition, 0x13 the
confirmation's text, 0x1a the campaign entry, 0x29 the game kind (0 story, 1 tour, 2 multiplayer), 0x2a the
confirmation's answer. The debriefing's continue and abort share a place: continue is shown after a success or
outside the story, abort after a failed story mission (FUN_100e2386, the button's +0x88).

### Campaign (0x101ace60) and the front line (0x101af0a0)

39 entries of 127 bytes: scenario[9], briefing[9], cutscene[9] (ZL_CUTnn, AVI), title[100]. Entry 0 is the intro
(M00_BRF1, B51MOVIE), 1..32 the story's missions, 33 the ending (ZL_CUT16), 34 the random mission, 35..38 training.

The briefing map (FUN_1008994f, drawn by FUN_100af954): three PCX maps (B05_BASE, B05NORTH, B05SOUTH; B62_* full
screen for the situation). For each column x (stepping over the image's bytes per line, 272 for the 271-wide B05
maps, which also scales x), t = the front line's height there, linear between 19 points at x = 0, .1, .15 ... .9, 1
(0x101a9fd8) with heights from the story's table row for the mission (19 floats per entry; other game kinds keep
their own in the save), clamped to 0..1. North map rows 0..(t - 0.15 t^2) H, colour 7 at t H, south map from
(0.15 t^2 + 0.7 t + 0.15) H; the base map between. Then the frame B05MAPOV. Pixel-exact against the original.

### BRF (FUN_101100b6)

name[13], name2[13], text[0x400] (the summary, at 0x1a); i32 n + n x 0x4a0 debriefings (name[32], title[128],
text[0x400]; [0] success, [1] failure); i32 n + n x 0x2d objectives (name[32], file[13]); i32 n + n x 0x33 map
markers (f32 x, y in 0..1, icon[13] upper-cased, label[30]); f32 x4, the situation text's rectangle in 0..1; text
[0x400] the situation; i32; i32 n + n x 21 narration parts (i32 seconds, i32, wav[13], '.' cut).

### Text (FUN_10032e5f, FUN_10033a59, FUN_101833ab)

A glyph's bytes go through the window's 256-entry table, the identity but for 0x0e, the text colour (FUN_10034a24);
0xff is not drawn. Left-aligned text: lines break at '\n' and past the width at the last space, tab or '-' (dropped;
a line without one loses the overflowing character); a tab becomes 10 - x % 10 '{' glyphs (1 pixel wide, empty).
Centred text: x = (width - the width up to the overflowing character) / 2. Wrapped height (FUN_10034645): lines x the
font's height. The briefing's summary: DEVDDEUT, colour 0xfe in (353, 195)-(619, 365); the situation: SERPDEUS.

Lists (FUN_10002f9f / FUN_1000364b): the selected item in the selection bar, centred in its height; the items before
it upward from the bar, those after it downward, clipped to the inner area; DEVDDEUT, 0xfe. The game list matches the
original pixel for pixel.

### Saved games (CHARINFO.HG1; FUN_101371a2 / FUN_101373bf)

i32 count, i32 x3, i32 the records' size, zlib data (compress / uncompress; the original writes as many bytes as the
uncompressed size, so the file has junk after the stream). A record (FUN_10111ce0): two strings (name, description;
i32 length, i32, UTF-16 x length + 1), i32 type (2 story; 0 / 1 tour; 3 / 4 multiplayer), i32 stat[26] (2 rank, 10
missions reached, 12 the current one), i32 [8], [14], [22], 10 x 20 bytes, f32 front[19], 128 bytes, 10 strings. A new
story game (FUN_10110eaa): stat 7 = 1, 8 = 1 << stat 7, 10 = 1, 12 = 1, 16 = 1, rank 3, the 20-byte records start
with 1; the rest 0. It matches a save written by the original byte for byte.

## Sound

The shell plays its WAVs through DirectSound as 22,050 Hz 8-bit mono, copying the whole archive record (header
included) into the buffer (FUN_1003293b, FUN_10032bb2). Two channels:
- the screen loop (FUN_1003293b): looped, volume -1500 (-15 dB). Entering a state (FUN_10029a8a) starts the screen's
  sound, FUN_100277c5's fourth argument: -1 keeps the playing one, -2 none, else an index into the WAV table at
  0x101ddc50 (41-byte records: 1 AFXSHABK, 2 AFXSHABR, 3 AFXSHADB, 4 AFXSHANB, 5 AFXSHASB, 6 AFXSHAVB). B00, B01, B15,
  B20: 6; B05, B12, B16, B24, B25, B46, B47: 2; B06, B17, B39: 3; B03: 1; B02: 4; B09: 5; the rest and every popup -1.
- the voice (FUN_10032bb2): one at a time, full volume. The briefing's narration (FUN_10072f4e) plays part i's WAV
  once clock() / 1000 reaches the sum of the earlier parts' seconds (BRF narration list); M01's one part is
  M01_BRF1 (21.3 s, listed as 22).

Music (HGSIM): the mission record's music name, "track<n>" (sscanf "%d" past the first five characters,
0x10015cdc), is CD track n, played by MCI from the start of track n to the start of track n + 1 (0x1008b8e9) and
restarted when it stops (polled every 0x169 ticks, 0x10015e1a). With a wavmap.ini in the game folder ([WAVMap]
DVDDrive, Track1..Track40, DVDMoviePath; 0x10015a38; a DVD support path whose release is not known) the sim plays Track<n>'s WAV file instead. Missions 1-32
use tracks 2-9; the game CD has audio tracks 2-12. The shell itself plays no music.

## Sim: the player's gear moving

- Time: the sim's clock counts 5 ms ticks (0x1001fe62 sets the period to 5; 0x1001ff23 makes each frame's delta
  DAT_10130770 in ticks). Speeds are units per tick.
- Vehicle classes (0x1010b5a8, 32 bytes each: type, init, then the class's functions): types 1, 2, 4, 5, 6, 8, 9, 10
  share init 0x100623d5 and 0x1005cf76 / 0x1005d75c / 0x10060491 / 0x100620b8 / 0x10062363 / 0x10062387; type 3 has
  0x10094777...; type 7 0x1002bb2b... The player's control block is 0x101334d8 (0x5c bytes; others +0x29c of the
  vehicle): +8 the throttle (0..1/64), +0xc the turn (-1024..1024), +0x59 the skate toggle.
- 0x10060491 (the gear's control step): throttle target (+0x78) = control +8 x the factor (+0x500, 1) + 1/64; it
  lags into +0x7c; the speed target (+0x28) = (+0x7c - 1/64) x the top speed (+0x4d4); halved and negated when
  skating backwards (+0x59). The turn rate (+0x38) = turn / 1024 x 90 x 1.1 (0x101013a8, or x 1.5 / x 0.55 by the
  gear's state) x cos(an angle, 0x1006f3e6).
- 0x10060f19 adds 1/512 to the inactive throttle when the absolute turn input is at least 1e-7 or the
  feet-to-torso alignment flag is set. In a retail Tour Hunter, both throttle values read exactly 1/64 at idle
  and during a stationary crouch. The earlier reading of the turn threshold as zero was incorrect.
- 0x1004e6a0 (the gear builder): top speed = speed points x 47.1744 (0x10101154). The points are the sum of the
  engine-type equipment's table values (0x100eb862 + id x 0xaa, plus the options in 0x100ff068 by the record's
  bitfields), less an overload penalty from weight / capacity (0x1003d251: 0, -2 ... -8).
- 0x1005d75c integrates: acceleration = (target velocity - velocity) / 45 when the frame is under 45 ticks (else /
  the frame), position += (frame x acceleration / 2 + velocity) x frame; gravity 0.0296 (0x10110088).
- Grounded vehicles with negligible vertical velocity suppress gravity (0x1005dfe8). The move clears the driven
  ground flag (vehicle +0x7c), then sets it if the height above the surface is below 1e-7 (0x1005ec67 / 0x1005ed65).
  X87 subtracts the standing height and the surface before rounding. A rounded resting height can therefore be
  slightly above the usable contact threshold. In a fresh mission-one Hunter capture at height 318.272766, the
  standing height 245.272751 and surface 73.0 leave a positive residual. The flag and horizontal acceleration
  alternate each frame until the Hunter leaves that plane. The regression in tests/test_sim.c replays the captured
  frame sizes and matches z = 69704.50 and vz = -5.000 after 310 ticks, to within 0.01 units in position.
- MEASURED (tools/ref/simlog.py, mission 1, the Hunter): top speed 330.221 (7 points), so 5.155 units per tick at
  full throttle, shown as 40 km/h. The keys 1..9 set the throttle to 0, 1/9 .. 8/9 (x 1/64) and 0 to full. Left /
  Right put -1024 / 1024 in the turn. The heading turns at 85.0 degrees per second at full speed (+0x38 reads 77.196,
  x 1.1), 99 standing. The speed, velocity and turn rate behave as first-order lags of 45, 125 and 54 ticks.

## The other vehicles (GPS placement, traced; checked against the running original)

- Every GPS record but the player's (role 0) is a vehicle; its GDF names the model. DoFirstObjtv (0x10066a68 ->
  0x1004271a) puts each group's leader on its objective-0 navpoint (the player's rule) facing the nav's heading; the
  others go to their formation slots (0x100428c2): the group's formation slot offset, less the leader's slot offset
  (0x10042603), through the leader's matrix (0x10051940), facing the slot's own heading.
- Formations: FTBL chunks (0x100bfca4), up to 32: name (16), then slots of i32 x, z, heading (x 1/65536, 0x10103868).
  A group's formation by name (0x100424be, case-insensitive): GRP chunks (0x100c0005, 16 names of 0x11) and STAR
  chunks (0x100bfeee: per group 0x18 bytes, `+4` the group's side, `+8` the formation name; /OE= and /OF= on the
  command line override it). A vehicle's slot is its order within its group (the GPS loader's per-group counter,
  0x107c8ee4; traced: 0x100425c9, see "Vehicle slots"). Mission 1's groups all fly "Star".
- Sides: STAR `+4` (0x107c8ef4, read by 0x10042b07). Mission 1: 0 for the player's group, the Orca and the
  Redjackets, 1 for the rest.
- Heights: on the ground at the standing height (the SOL_ point). The port places the unpowered class 5 Orca at
  terrain height. The class 8 Redjackets stand on their soles. Both flight classes use 4000 as their normal target
  altitude above terrain (+0x520, 0x100c4e37 onwards). The altitude lag begins at the aircraft's placed height and
  takes it toward the flight mode's target as the engine comes online.
- The vehicle class: after the GDF's parts, a 0x3c-byte block (first word 1 or 2, the GDF's version), whose `+0x28`
  (the template's `+0xb4`) SimMain switches on: 1 gears, 2 (read as 4) ground vehicles, 5 / 8 aircraft, 9 infantry.
- Checked: all 11 of mission 1's vehicles at the original's positions and headings at the mission's start.

## Vehicle models (GDF skeletons)

- Parts (0x438 bytes): `+8` the segment type, `+0x10` the damage zone (0 in infantry and vehicle GDFs), `+0x54` next
  sibling, `+0x78` first child, `+0x7c` six detail-level model names of 0x20, `+0x15c` the part's pivot, `+0x168` ten
  links of 0x48 (`+0` 1 when used, `+0x24` x, y, z).
- 0x1004da65 / 0x1004dc8f build the object tree: the k-th sibling sits at the parent's k-th link less its own pivot;
  a part with no model still takes a link; a model name starting 'g' (the gears') means the next detail slot's name
  is the one drawn (gd12trhp for gd11trhp). The part's `+0x10` goes to the object (the hit zone).

## Damage zones (traced; every zone of mission 1's vehicles checked against the running original)

- The gear block keeps 17 zones of 0x3c bytes (`+0x88` -> block + 0x1591): `+0` armor, `+4` armor at the start,
  `+8` internal, `+0x36` flags (0x2000 destroyed).
- Version 2 GDFs (gears, 0x1004e6a0): equipment record kind k (1..16) is zone k. Armor = the record's `+8` (+5 / +10
  by the template's `+0xc4` bits 1 / 2). Internal: kinds 1 and 8..16 the equipment table's points (0x100eb852 + id x
  0xaa); kind 2 three options, kinds 3 / 4 and 5 / 6 five: (points + each option's add) x each option's multiplier,
  truncated. The options are 4-bit fields of the record's `+0xc`, each plus a base (2: 6, 9, 0xb; 3 / 4: 0xe x 3,
  0x16, 0x13; 5 / 6: 0x18 x 3, 0x1d, 0x20) indexing 0x100ff058 + n x 0x98 (`+0` add, `+4` multiplier). Kind 7: `+0xc`'s
  low 16 bits, over 950 only a fifth of the excess counts (0x1003d744). All internals x an overload factor
  (0x1003d0a5), 1 for the gears checked.
- Version 1 GDFs (vehicles, infantry, 0x1004f86d): the kind picks the zone (1 / 2 -> 2, 3 -> 1, 5..0xc -> 4,
  0xd..0x14 -> 3, 0x16..0x1a -> 6, 0x1b..0x1f -> 5, 0x20 -> 7, 0x21 -> 14, 0x22 -> 16, 0x23 -> 13, 0x24 -> 15,
  0x26 -> 11, 0x27 -> 9, 0x29 -> 12, 0x2a -> 10, 0x2c -> 8); armor `+8`, internal `+0xc` (plus bonuses for some ids,
  not modelled).
- The player's Hunter reads 6 x the internal points in the running original (MEASURED; where it comes from isn't
  traced).

## Weapons and shots (traced)

- The weapon table (0x101192f0 + type x 0xd6): `+0` a per-tick function, `+4` the shot function (0x100bb425 shells,
  0x100baf31 beams), `+8` flags, `+0x10` the shot kind, `+0x18` the sound id, `+0x20` keep firing while held,
  `+0x2c` the burst, `+0x30` / `+0x34` rounds per magazine, `+0x38` the shot's gravity factor, `+0x3c` its speed
  (units per tick), `+0x54` the reload and `+0x58` the interval (ticks), `+0x5c` its life (ticks; speed x life is the
  range), `+0x78` the power, `+0x7c` the damage multiplier, `+0x80` the chip damage, `+0x84` (u16) the damage mode,
  `+0x92` the HUD icon, `+0xb2` the firing sound.
- Slots (0x100ba550): a pull on a ready slot starts a burst; a shot every interval ticks (the pull's tick counts),
  each using a round; then the reload; weapons with `+0x20` fire again while held. The slot's `+0x28` adds to the
  power: by the record's ammunition option (`+0xc` low 16 bits -> the option's `+0x1c`: 1 -> +5, 2 / 3 -> +10).
  Version 1 vehicles: the weapon records are those of weapon zones; type = the record's `+4`, rounds = `+0x68`
  magazines x `+0x30` x the burst (checked: the Antelope's LAC 1200, the infantry's LMG 1600, the Redjacket's 4 / 8 /
  200).
- Shots (0x100bb425, a pool of 0x200 at 0x1078d0e0, 0x156 bytes each): velocity = the aim direction x speed; vertical
  acceleration = -0.0296 x the gravity factor; position += (acceleration x frame / 2 + velocity) x frame, velocity
  += acceleration x frame (0x100191d7). The aim direction: from the mount toward a point on a 150000 ray along the
  vehicle's aim, at its aim distance (the vehicle's `+0xb0`; its setter isn't traced).
- Mounts: the POF point a gear's equipment kind names ("POF_AWLA" + n x 9 at 0x10100ec0: kind 8 EWEN, 9 AWRA,
  10 HWRH, 11 AWLA, 12 HWLH, 13 TWRU, 14 TWLU, 15 TWRL, 16 TWLL).

## Damage (0x1005c1f8, 0x1005ab68; traced)

- A hit on zone z: penetration = power - armor (modes 3 / 4: power - armor / 2). Penetrating: d = (int)(penetration
  x multiplier); with armor left, mode 1 takes d off the armor, mode 2 d / 2 off both, modes 3 / 4 d off the
  internal; armor below zero spills into the internal. Not penetrating: the chip damage comes off the armor the same
  way. Internal at 0 destroys the zone (0x1005a9c6 -> 0x1005ab68): zone 1 destroys a gear or infantry; zones 2 and 7
  destroy 3, 4, 1 and the vehicle; 8 and 17 the vehicle; 3 / 4 (arms) and 9..16 (weapons) come off; 5 / 6 (legs)
  cripple. Infantry (class 9) play AFXINFD1..3.
- The hit's zone is the object's (the part's `+0x10`) the shot's segment strikes (0x100229d9, not traced).

## Objectives and the mission's outcome (traced: HGSIM 0x10066090 .. 0x1006932f)

- **MTBL** (0x10066090), one per group: chunk `+8` group, `+0xc` the group's time limit (-1 none), `+0x12` / `+0x1d`
  the mission's success / failure voices; objectives of 0x97 bytes from `+0x26`, each: `+0` type, `+4` 'V' shown in
  the objectives list, `+6` all conditions (else any), `+0xa + k * 4` eight conditions (letter 'C' done, 'S'
  succeeded, 'F' failed, else none; then the objective and the group), `+0x2a` time limit, `+0x2e` order, `+0x2f`
  'M' mandatory ('N' / 'O' not), `+0x34` / `+0x3f` its success / failure voices, `+0x4a` the BTAG of its targets,
  `+0x53` / `+0x55` the group and objective an action works on, `+0x57` its text. Runtime records: 0x10290cba +
  objective x 0x13f + group x 0x4fc3a (`+0` state: 3 pending, 5 done, 6 failed, 8 failed by an AI group;
  `+0x67` / `+0x6b` start / end, `+0xee` target count, `+0xef` targets (index, kind)).
- Targets (0x10066794, as each chunk loads inside a BTAG): navpoints (kind 1; NAVP `+0x1a` mask), vehicles (2; GPS
  `+0x18` flags) and structures (4; GT `+0x12`), masks widened by 0x100c1120, matched by BTAG name and mask, 0x28 per
  objective at most, in the order the chunks are read (NAVP, GPS and GT as they come; USERSTAR where its INCL is).
  The player's own record (USERSTAR, flags 0x4006 from the shell) is a vehicle target too.
- Time: sim seconds of 181 ticks (0x1028fc10 = clock / 0xb5).
- Each objective steps (0x100684db) when active (0x100683d6: not done, conditions met; 0x10 and 0x8000..0x8002
  always): 1 / 2 every target destroyed (vehicle `+0x18` & 0xe, structure `+0` & 0xe); 4 a target destroyed fails
  it, its time running out completes it; 8 / 0x20 a target nav visited by the group (0x20 also the group's other
  mandatory objectives done); 0x100 the group's leader within a target nav (radius NAVP `+0x18` x 100, 20000 if 0;
  aircraft, classes 5 / 8, measured flat; an AI group only for its current objective); 0x2000 the leader outside;
  0x4000 a target hit by the group (vehicle `+0x14c`); waits 0 / 0x200 / 0x400 / 0x800 complete when their time runs
  out; others fail when it does. Actions: 0x10000 / 0x20000 the group (arg) wins / loses, 0x40000 toggles an
  objective's display, 0x80000 / 0x100000 fail / complete one, 0x200000 / 0x400000 reset a group / one.
- The group's mission (0x1006932f): won when every mandatory objective is done, lost when one failed, timed out at
  its limit (state 2 / 3 / 4, 0x10290cb8). The player's group ending sets 0x10131968 (the end of the sim). A group's
  current objective (0x1028fc20) is its first active one whose type is below 0x10000.
- Announcements (0x10067cfc, once per objective, 0x1028fc60): "<text> <completed / failed>" (blank for hidden
  objectives) and the objective's voice through the radio queue (see "Voices"); the mission's own voice when the
  group is won / lost / out of time (0x100680d0: MTBL `+0xa` / `+0x15` / "BET68"). In both, a voice name holding
  "avon" gets 's' as its fourth letter when the player's gear (+0x613) is South (1), one holding "avos" 'n' when
  North (0).

## Voices (the radio queue)

- Every spoken line is a sound by name: "WAV" through the file lookup, so the English variant WAVX in the archive
  (avon* North, avos* South, avom* the missions' own lines). First, 0x1006a7a6 tries `<name>.sfl` in a KEATING
  folder (0x1006a65c: the game folder, then the CD root, "%s\\*.sfl"); neither disc has one, so its handle is 0.
- The queue (0x10016aa0): 8 slots at 0x1012fe88 (0x6b bytes: +0 used, +4 name, +0x14 second name, +0x24 / +0x28
  the names' .sfl handles, +0x2c the text's end time, +0x30 priority, +0x34 text of 0x33, +0x67 next). The caller
  passes a record {name[16], text*, sfl}. Priority: the sound table's 0x107f9780[id * 8] (id from the name registry
  0x10007abc; the table is -1 but for the 0x2c effects of 0x10108d08). Inserted before the first waiting message of
  lower priority; a waiting message with the same names is a duplicate (dropped when the table's +2 count is -1).
- Starting (0x10016f28): sound off (0x1012d488 / 0x10108c30 bit 2), the text is shown for 0x712 ticks instead.
  Sound on: one name plays it (0x1000825f flags 0x2b11); two need both sounds to exist (0x100a2bc9) and play the
  first with the second chained (0x5622, the channel's +0x334). 0x101301e4 is set while it plays; the sound step
  (0x1002dc30) plays the chain or clears it, and 0x10016e7d moves to the next message that starts.
- The gear computer (0x100176df(subject, verdict)): subject 0x1010a4a0 + faction x 0x420 (44 names of 0x18: IRED,
  LOWL, APLT, IDTR, SENS, CAMR, ENGE, ENGE, ARM_, LEG_, GDMC, FIRE, TORS, TORL, HEAD, COCK, SATL, WDED, the weapon
  kinds MGU_ .. MIS_, INCM, GRPF, GDED, TDED, VDED, ADED, EDED, SATC, HYDR, INTW, POWL, JJET, each "AVON" / "AVOS" +
  it), verdict 0x1010a3e0 + faction x 0x60 (DISE, ENGA, DAMG, DEAD; -1 none). A vehicle destroyed (0x10059e9d) that
  is the player's enemy (0x10042b07 = 1) says GDED / TDED / VDED / ADED / EDED for its type 1 / 3 / 4 / 5 and 8 / 10.
  The damage reports come from the critical-hit table (0x1005b5c6: e.g. 0x1c20 IRED DEAD, 0x1cb6 ENGE DAMG ... and
  9000, a weapon destroyed, by weapon type 0x1005bfca).
- The radio commands (0x100173e1 / 0x10017566) pick wingman replies from the AVOSH001 .. tables (0x1010a128); not
  done.
- Mission 1's table runs on its own data: start objectives complete at once; actions pre-complete "Destroy Returning
  Patrol" and "Destroy Fleeing Antelope Jeep" and re-open them when the player reaches Echo (WPPL01), which also
  starts the Antelope's flight (group 5's timer and its chain of go-tos WPEN51..57); leaving 240000 from the start
  (WPPL99) loses the mission; losing the player's gear fails "Defend Your Unit" and loses it; destroying every enemy
  and the base's 13 structures completes "Defend Your Unit" by action and wins.

## Sound effects (traced: HGSIM's sound calls) - src/sfx.c

- Sounds go by name through a registry (0x10007abc: name -> id, counted) and the sound block 0x1012d488 (16 channels;
  channel 0 is the radio's, 0x10007bf9). Channel choice: a free one, else the last whose priority (its flags' low
  byte) is below the new flags; a channel playing the same sound refuses the new one when both carry 0x100 (or both
  0x400), and with both 0x200 the old one stops. 0x2000 loops. Volumes are DirectSound's hundredths of a dB; under
  -6000 nothing plays (0x1000825f). The frequency argument is overwritten (the sound table's +4, else 11025), so every
  sound plays at its own rate.
- Flat sounds (0x10008723 name, volume, pan, -, priority), looped (0x10008788), placed (0x1000863a x, y, z, name,
  quiet, priority, vehicle): x, y, z the camera minus the source (some callers pass the opposite); distance d gives
  -2500 x (d/100)^2 / 250000 (0x10008bbe, silent past 50000), 1000 less when `quiet` (the callers pass the cockpit
  view's flag 0x101316f4, set by 0x10037a72), a start delay of d x 0.00549 ticks (the sound's travel), and the pan
  sin(camera heading - bearing) x 10000 held to +-7500 (0x1000889f, the bearing from 0x100b0d4b's atan2).
- Shots (0x100ba550): a weapon whose flags (+8) have bit 0 or 1 plays its sound (+0xb2) as each shot leaves: the
  player's own flat in the cockpit, others placed; bit 1 adds 0x400 to the priority. An empty trigger plays AFXWPMTY
  at -10 dB (-30 dB for a missing slot).
- Hits on a vehicle (0x1005c1f8): pierced, the weapon's hit sound (+0xc2, AFXWI*); not, AFXWISTB (the player's own:
  AFXWISTB or AFXWISHR at random, -20 dB). The player's flat at priority 0x50, others placed at twice their offset,
  priority 10.
- Effects (0x1001b3a1, the table 0x1011b968, 0x3c bytes each, 0x4d of them): a shot's kind (+0x10) picks the effect,
  changed by what it struck (flags from 0x100191d7: 0x100 a vehicle, 0x4000 the player's, 0x2000 its zones 1 / 2,
  0x400 an object of type 0x800): e.g. kinds 1 / 2 / 6 on a vehicle 0x4b, 4 / 0x39 / 0x3c 0x4a, 5 0x2a, 0x3d / 0x40
  .. 0x42 0x2a. The effect's +8 > 0 and its chance +0xc (percent, -1 always) let its sound (+0x2c) play, placed -
  but only once the effect has started (see "Effects": a kind with no pool returns first, silent).
- The player's gear (0x100620b8): at the start AFXHGENG at -20 dB; after 0x43e ticks (and a random part) it is
  running (state 2, flag 0x2000) and AFXHBEEP sounds. Weapon select AFXHDWPS. Missile lock AFXHDMLG pan 5000, lost
  AFXHDMLD pan -5000 (0x10021a8d). Skating AFXHGWEN / AFXHGWHE (looped) / AFXHGWDE; jump jets AFXHGJJT / AFXHGJJF;
  footsteps AFXHGWKL (0x1003f7b0's step event); landing AFXHGCOO / AFXHGJLR; infantry deaths AFXINFD1..3.
- A nav reached by the player (0x100673af / 0x10067855, its +0x10 set): its flag 0x20, AFXHDSAT at -25 dB.

## Critical hits (traced: 0x1004e320, 0x1005b5c6) - src/combat.c

- Gears only (class 1). The crit slots (+0x617, 0x50 per zone, counts +0xb67) come from a table by the gear's type
  (+0xbdb: 1..5 from the torso record's id in the builder's switch, 0x1004e6a0) and the zone's group (0x1010e670:
  zones 1..17 -> 0 1 2 3 3 4 4 5 6 6 6 6 6 6 6 6 0). The fill writes slot list z - 1 from group[z - 1], the crit code
  reads list z (the zone number): zone z uses group[z]. Slot ids: 0x1b8a the zone destroyed, 0x1bbc nothing, 0x1bee
  the low-light / satellite uplink (if fitted), 0x1c20 IR / autopilot (if fitted), 0x1c52 camera, 0x1c84 / 0x1cb6
  engine (the throttle factor +0x500 x 0.9 / x 0.5), 0x1ce8 engine dead (x 0), 0x1d1a / 0x1d4c sensors (+0xbe3 halved
  / cleared), 0x1d7e arm actuator (+0xbd7 - 1), 0x1db0 leg actuator (x 0.9), 0x1de2 hydraulics (x 0.9, +0xbd7 - 1),
  0x1e14, 0x1e46 torso (twist stops), 0x1e78, 0x1eaa power (a 0x21f-tick stun), 8000 cockpit, 9000 the zone's weapon
  (0x1005bfca: off, reported by its type). A used slot becomes 0; a 0 passes on to the next slot.
- When a hit reaches the internal points (and the zone stands): two rolls (0x1005c1f8), slot -5 / -1 / 0 / 1 / 5 by
  5 / 20 / 50 / 20 / 5 percent, plus the damage / 50, held to the zone's count.
- A leg destroyed (0x1005ab68, zones 5 / 6) sets +0x500 to 0: the gear can't move.
- The player's report for each (0x100176df, only while the gear runs): see "Voices".
- Difficulty (0x1004e4cc): for the player's side (the vehicles whose player record's +8 is the player's) in a
  single-player game every zone's internal points are multiplied by 12, 6 or 1 by 0x1014a564 + 5 (0, 1, 2).

## Radio menus and the keys (traced: GAMEKEY.MAP, 0x10114dc7, 0x1003b3ba, 0x10063231)

- GAMEKEY.MAP in the game folder names the sim's commands' keys (the command table 0x10114dc7: id byte + name): F1
  MISSION_CHANNEL_MENU, F2..F7 SQUADMATE1..6_CHANNEL_MENU, F8 radar map, F9 target display, F10 ordinance view, F11
  HUD, F12 DISPLAY_OBJECTIVES, c cockpit view, 1..0 throttle, x / Shift+x radar zoom, a autopilot, i infrared, l
  enhanced vision, Ctrl+Alt+x self-destruct, Alt+p pause.
- A channel key (0x1003b3ba, commands one above the table's ids) opens its menu (0x10062afd: toggles; AFXHDMSB) when
  the squad mate is there (0x1000edfa), else AFXHDWPS. In an open menu the keys '0'..'9' pick an item, Esc closes
  (0x10063231).
- The mission channel's three items (0x100096c3 / 0x100097a7 / 0x1000988b) are the player's group's last shown
  objectives of type 0x8000 / 0x8001 / 0x8002 ("NO MESSAGE" when none). Picking one (0x10009d0e) changes its type to
  0x10000: at its next step it completes (its arg group is -1 in every shipped mission), speaks its voice, and the
  objectives waiting on it go on (the air strikes, the Orca's calls ...). Objective 0 can't be sent.
- The menus are records (0x10105bbc .. 0x10106ae8): a header {title, ?, item count, ...} and items of 0x14 bytes
  {text, handler 0x10064a52, its command record (0x101057c0 + n x 0x28, the function at +0x24), 0, type}. The six
  SQUAD MATE n CHANNEL menus (0x101063b4 ..) have Attack My Target (0x10009aa4: order 2), Flank my target (0x1000996f:
  0xd), Defend my target (0x10009bd9: 7), Scout my target (0x100099d6: 0xe), Get to cover (0x10009a3d: 0xf), Return
  to Formation (0x10009b72: 5) and "(Esc to exit)"; the lance menus (Status, Attack, Flank 0xb, Defend, Return, Engage
  at Will 3) belong to the command channels. Disengage isn't on any menu.
- An order (0x1000f2b0(mate slot, order), the mate the player's group's vehicle with +0x10 == slot, running): 2 needs
  the player's target (+0xec): none - nothing; the mate itself or a friendly vehicle, or a 0x100 object - refused
  (reply 0xc); else taken (reply 1). 0xd needs a vehicle target other than the player (reply 8). 7 any target but the
  mate (reply 3). 0xe the player's nav (+0x114, reply 10). 0xf a hostile to hide from with cover within 30000
  (0x1000f0f4 / 0x100279a3: reply 9; none 0xb, not sent). 5 always (0x2201, reply 2). Refusals reply 0xc. Taken
  orders go to the mate (0x1000eec9(player, mate | 0x200, order, target)).
- Replies (0x10017566 -> 0x100173e1(slot, line)): 1 line 2, 2 line 7, 3 line 3, 4 line 5, 5 line 6, 8 / 9 line 4, 10
  line 1, 0xb line 9, 0xc line 8; others (0, 6) the "ALLPOINT / P2 / P3" + 0x1010a200 pair. Line n of the mate's set
  (0x1010a128: 20 sets of 10 names, AVOSH, AVOSR, AVOS3..8, 14, 00, 13, 9, 15..19, 2X, 11, 12); slot 0 speaks both
  the first and second mates' lines; line 0 alternates the set's first two (the STARMATE_SET_* keys, 0x10009e91).
  Mates 1..4 only. A mate's set (0x1010a178 + (slot - 1) x 8): its vehicle record's +0x192 at load (0x1000a223 ->
  0x10017766: 0xffff 0, below 9 + 1, else - 1; slot 4 is skipped), -1 (silent) when never set.

## Cutscenes (traced: HGSHELL 0x100ffd56, 0x10147527, 0x1010699f, 0x100fc5b4) - src/movie.c

- The transition state 0x0e plays the campaign entry var 0x1a's movie (the entry's +0x12; at entry 0x20 with the story
  done, 0x21's ZL_CUT16: 0x100ffd56 switches when var 0x1a is 0x20, the game's stat 11 is 0x20, var 1 is 6 and HGCAR
  +0x10 is 2) through 0x100319d5, then goes to var 2. The player (0x100319d5 -> 0x10022dce, DirectShow): B00BACK1 /
  B00BACK2 are drawn on the screen, then a popup window over it holds the video window: 640 x 480 at (0, 0), black
  border (IVideoWindow Left / Top 0, Width 0x280, Height 0x1e0, BorderColor 0); the video twice its size
  (IBasicVideo DestinationWidth / Height = 2 x its own) at DestinationTop 0xf0 - its height, DestinationLeft left
  at 0. WM_KEYDOWN, WM_LBUTTONDOWN or WM_QUIT end it. NDEATH / SDEATH
  play when the pilot dies, by side. The files: wavmap.ini's [WAVMap] DVDDrive / DVDMoviePath, else the CD's VIDEO
  folder. Disc 2 holds them: Indeo 5 (IV50) 320 x 192 (B51MOVIE 320 x 240) at 15 frames a second with 11025 Hz mono
  PCM.

## Shell animations (traced: HGSHELL 0x10031e3d, 0x10032469, 0x100323c3) - src/smk.c, src/shell.c

- A screen's builder lists its Smacker animations (FUN_100158a0: picture record, mode, buffered): B02 0x45 / 0x46 loop,
  0x48 / 0x49 / 0x47 still; B09 0x21f rests, 0x222 loops, 0x21e / 0x220 / 0x221 still; B15 0x241 / 0x242 loop,
  0x23e / 0x23f / 0x240 still. Files: SMK\<name>.SMK in the game folder, drawn at the record's place in the screen's
  own palette (SmackToBuffer into the 8-bit screen).
- Modes (0x100323c3, the end of a run in 0x10032469): 0 plays once, 1 loops, 2 loops with rests (a run's end notes
  time(); once more than 5 seconds have passed, each pass of the loop restarts it when (rand() & 0xfffff) == 0, MSVC's
  rand being 15 bits: 1 in 32768; srand(time) at the start, FUN_1002fb63), 3 plays once while the shell waits (0x1003236d: the next actions run after it), 4 waits. A button's
  action FUN_10015965(slot, mode) changes one: the landship's doors play slot 2 / 3 / 4 in mode 3 before going to the
  briefing / barracks / game list.
- The Smacker files: SMK2, no sound tracks (and 0x10031e3d turns Smacker's sound off); the port's decoder matches
  FFmpeg's output on all 16 files. The archive's b15d1smk / b15d2smk / b15ucsmk WAVs are named by nothing in the
  binaries: the animations are silent.

## Gear design: the builder's sums (traced: 0x1004e6a0 and its helpers 0x1003d0a5 .. 0x1003e6e9) - src/gear.c

- Per version 2 record (kind, id, armor +8, options +0xc): the equipment table 0x100eb846 + id x 0xaa (+0 a weapon's
  weight, +4 capacity, +8 the torso's full armor, +0xc internal, +0x10 handling, +0x14 stealth, +0x18 sensors, +0x1c
  speed, +0x20 the speed cap), 0x10101d90 + id x 12 (weight, +4 a weapon's capacity), the options 0x100ff058 + n x
  0x98 (+8 handling, +0xc stealth, +0x10 speed, +0x14 cap, +0x18 sensors) and their weight / capacity 0x10103398 + n x 8.
  Option indices: torso fields (+0xc bits 0-3, 4-7, 8-11) + 6 / 9 / 0xb; arms (5 fields) + 0xe, 0xe, 0xe, 0x16, 0x13;
  legs + 0x18, 0x18, 0x18, 0x1d, 0x20; the engine (kind 7) +0xc's high 16 bits; the head's flag bits 0-7, 9-11 are
  options 34 .. 44.
- Sums: speed = torso + legs + (int)sqrt(engine rating, +0xc low 16) + options; the cap = torso + legs + engine +
  options; stealth = head + torso + engine (rating < 400: +1, 600..749 -1, 750..949 -2, from 950 -3) + options + the
  torso's armor against its full armor (equal -3, >= 0.75 -2, >= 0.5 -1); sensors = head + its flags; handling =
  torso + arms + engine (600 / 750 / 950 steps); weight and capacity over every record, weapons included, the torso
  bit 12 adding 500, plus the armor total x table[torso +0x68] + table[torso +0x64].
- The load f = weight / capacity: f > 1.26 the cap becomes 1; else the cap takes -5 (> 1.15), -3 (> 1.1), -2 (> 1.05),
  -1 (> 1.0), and the torso's armor ratio -3 (= 1), -2 (>= 0.9), -1 (>= 0.75) (0x1003d125); the internal points are
  multiplied by 0.25 / 0.5 / 0.6 / 0.75 / 1 (> 1.26 / 1.2 / 1.15 / 1.1, 0x1003d0a5); the speed takes -8 / -6 / -5 / -4
  / -3 / -2 (> 1.26 .. > 1.0, 0x1003d251). Then speed is at least 1 and at most the cap; top speed (+0x4d4) = speed x
  47.1744. The Hunter: 7 points, 330.22, as MEASURED.
- The head's flags give the crit effects' equipment: bit 0 IR (+0xbab), 1 low-light (+0xbaf), 4 autopilot (+0xc35),
  6 backup sensors (+0xbc3), 7 satellite uplink (+0xbb3), 11 (+0xbb7, spares the cockpit); a torso whose second field
  is 0 spares the power crit (+0xbbf); any limb spares the first hydraulics crit (+0xbbb).
- A vehicle starts at state 0 (AFXHGENG for the player), runs (state 2, flag 0x2000) after 0x43e + rand(0x16a) ticks;
  below state 2 its speeds are zeroed (0x10060491).

## Guided shots and beams (traced: 0x100bb425, 0x1001aec9, 0x100baf31, 0x10018a9c)

- A shot whose weapon has +0x86 bit 0 (copied to the shot's +0x7e) takes the slot's target (+0x18 / +0x1c: id and
  type 0x200 vehicle / 0x400 object). Each tick (when its age passes +0x82) the acceleration (+0x24..) becomes the unit
  vector to the target less the velocity's unit vector (vertical only without +0x7e bit 0x20). Within 3000 the
  velocity is multiplied by 0.95 once per simulation frame, after movement (0x1001ab58). Within 100 the shot is
  flagged 0x8000 and strikes on its next step. A destroyed target leaves it unguided. The port spreads the
  reduction over ten 5 ms ticks so high refresh rates do not keep the infantry's ATM from catching the Orca.
- Beams fill a pool of 20 (0x107b7ce0): each tick of their life the ray from the mount along the aim (0x100bcf44) is
  tested; a hit within the weapon's +0x50 counts; kinds 4 and 6 last one tick.

## Debriefing statistics (traced: HGSIM 0x10059e9d / 0x100191d7 / 0x100ba550, HGSHELL 0x100e27c9)

- The sim counts into 0x1028cae0 (0x21c bytes, written as HGCAR.CFG by 0x1001cf2a; the shell keeps it at +0x48 of its
  game object, read by 0x1012f1d8). Offsets: +0x13 the player's shots (one each, 0x100ba550), +0x15 / +0x17 / +0x19
  its shots striking side 1 / 2 / 0 vehicles (0x100191d7, by the struck group's side 0x10042b07), +0x1b shots striking
  the player's vehicle; kills (0x10059e9d, killer the player): +0x46 + kind x 2 side 1, +0x5c side 2, +0x72 side 0;
  by the squad's slots 1 / 2 (0x1000edfa: the player's group's vehicle with +0x10 == n; victim flags +0x18 & 0x1400):
  +0x88 / +0x9e + kind x 2 side 1 (+0xb4 / +0xe0 the others); the slots' deaths +0x142 / +0x144 (not counted while the
  vehicle's state is 5).
- The debriefing (0x100e27c9): Vehicle Kills = +0x48 +0x4a +0x4c +0x4e +0x50 +0x56 +0x5a (kinds 1-5, 8, 10); Hit Rate
  = +0x15 x 100 / max(+0x13, 1), held to 100, with '%'; Hits Taken = +0x1b; Squad-mate Kills = +0x8a +0x8c +0x8e +0x98
  +0x9c and +0xa0 +0xa2 +0xa4 +0xae +0xb2 (kinds 1, 2, 3, 8, 10 of each slot); Squad-mates Killed = +0x142 + +0x144.

## The AI's engage test (traced: 0x100a9020, 0x100ac524, 0x100ac328, 0x100ac1e0, 0x100abf2d)

- An AI node (0x100a9020) sets the vehicle's AI state (+0x1f8): 0x16 (evade) when an enemy shot within
  0x10103708 heads at it (0x100abf2d: its velocity's dot product with the offset above 0x10103660), else 0x17
  (engage) when 0x100ac524 says so, else stays.
- 0x100ac524: 0x100ac328 - in single play the player's vehicle, if of another side, within 15000 (0x1010370c) and
  seeing it (0x1000510e: the player's aim ray, 0x100bcf44, struck first by it or nothing; within an angle when asked);
  in multiplayer every vehicle of kind 0 / 1 likewise - or 0x100ac1e0: the next of its three attackers (+0x208, cycled
  by +0x204) that targets it (+0xec == it | 0x200, or +0x1a6), within 15000 and with its aim ray reaching it
  (0x10004d60).

## The briefing's squad and the launch (traced: HGSHELL 0x1013c185, 0x100ef574, 0x10076b6f, 0x100ff1e6) - src/squad.c

- The BRF record's i32 after the situation text (+0x2316 in the shell's copy) is the squad mask: bit 0 the player may
  go alone, bits 1..10 pilots 0..9 (mission 1 0x6: Janus, Reeves; 2 0x2; 3 0x1; 7..9 0x19; 23 0x7f9 ...).
- Pilots (0x100e7ebe / 0x100e8038): North Janus, Reeves, Warlock, Lucky, Statistic, Eagle, Lynx, Spike, Nihilist,
  Tagger; South Sabre, Viper, Stinger, Hector, Templar, Mouse, Pyro, Gator, Devil, Raven. Alive: the game record's
  +0x25c + k x 0x14 (first i32). Their gears: the record's strings at +0x1bc + k x 0x10 (the file's 10 strings).
- B05's two pilot lists (FUN_10076b6f at (22, 36) and (204, 36), linked so they never show the same pilot; arrows
  B05P1PR / NT, B05P2PR / NT): filled on entering when the game or mask changed (0x100ef574): mask 0 - "No squadmate"
  (-2 / -1); bit 0 - "No squadmate" first, then the living pilots, "No squadmate" chosen; one pilot bit alone - that
  pilot, list 2 "No squadmate"; else the living pilots in both. Each item is added after the list's current one and
  becomes it (0x10026927), so both lists end on their last pilot; then 0x10076f1a runs twice on the second list only
  (0x100ef972 / 0x100ef97d, ecx = +0x14): from its current item on, cyclically, to the first whose pilot isn't the
  first list's. Mission 1: Reeves on the left, Janus on the right, as the original shows (with Reeves dead, Janus in
  both). An item shows
  its portrait (0x11d + k, 0x128 + k North; 0x133 + k, 0x13e + k South: B05N1F01 ...) in (6, 4)-(138, 90) and its name
  (DEVDDEUT, colour 0xfe) from (10, 4) (FUN_1000f034). Choosing a pilot shows his gear (0x100efa6f: his string, or the
  gear list's current entry, stored as his). The gear lists (FUN_1009a07f, 0x1009a38b): the 25 stock GDFs of the
  table at 0x101c56f0 ("GACHEETA.GDF", 13 bytes each) whose record +0xb8 is the side (0 North), that have data after
  their equipment records (+0xd0) and whose tech (0x1005bb6d) is within the game's level (or the list's +0xba set),
  then the game folder's own *.GDF (findfirst / findnext in the current folder, the game's; not USERGEAR or a stock
  name) by the same tests, kept by their file name ("MYGEAR.GDF", the stock ones without the extension); the
  current entry is the last added unless findfirst found a *.GDF, which rewinds the list to its head (see the gear
  editor).
- The player's gear view (FUN_1008f28f at (383, 38)-(506, 127), the editor's view class with the same camera; its
  +0x4c, 0x1008f81d, loads the GDF and rebuilds its design, 0x100c0a61): the model, turning 7 degrees on every pass of
  the shell's loop (idle action 0xf, FUN_100f1446), and over it (FUN_1008f502) the short names (0x101aff98 + id x 0xaa,
  through the language table 0x1018c0e5) of its equipment records of types 5..10, from the rectangle's top left in
  font 9, colour 0xfe, a line each (the font's height, or the rectangle's height / their count when that is less). A
  gear over the game's level (its tech +0xb8 over +0xbc) is drawn with ambient 5 under the message 0x1024db40 (not
  done in the port).
- A gear's tech (0x1005bb6d): the highest over its records of the equipment's (0x101eec48 by id) and its options'
  (0x101ef3a0 by option index): by the equipment type (0x101b0004 + id x 0xaa) - 0 torso: options (o & 15) + 6,
  (o >> 4 & 15) + 9, (o >> 8 & 15) + 0xb and bit 12 option 51; 1: o >> 16; 3: (o & 15) + 0xe x3 (by nibble),
  (o >> 12 & 15) + 0x16, (o >> 16 & 15) + 0x13; 4: + 0x18 x3, + 0x1d, + 0x20; 2 head: bits 1..0x80, 0x200..0x800
  options 34..44; 5..10: o. A new story's North list: Cheetah (0), Hunter (0); the South's Iguana, Jager.
- The game's level (0x1011238e(0)): the experience (record +0x24 = stat 0, a third outside the story) against
  0x10112146's ladder (200, 500, 800, 1100, 1400, 1700, 2000, 2300, 2700, 3100, 3500, 3900, 4400, 4900, 5400, 5900,
  6400, 7000, 7600, 8200, 8800, 9500, 10500, 11000, 11500, 12000: level = thresholds reached, 0..26); the side's
  prestige (+0x8c [2] North / [6] South): <= -201 - 2, <= -101 - 1, > 100 + 1, > 400 + 2, > 800 + 3 (to 26); the
  chapter (+0x40 = stat 7): 0, 10, 11 at most 17; 4 at least 4; 7, 9, 0x12 at least 13; 0xd at least 2; 0xe at
  least 8; 0x11 at least 17.
- Launch (B05 button 0x11): vars 0x13 / 0x14 = the lists' pilots (0x1001c505), then 0x100ff1e6 writes USERSTAR.BWD:
  0x5a-byte GPS records - the player (group 0, +5 leader 1, +6 role 0, +0x18 0x4006, +0x1a 0x400, gear USERGEAR),
  wingman 1 (leader 0, role 2, +0x1a 0x480, voice +0x16 = pilot - 1 North / + 9 South, his gear) and wingman 2 (voice
  = pilot). The sim gives each vehicle of the player's group its slot's reply set (0x1000a223 -> 0x10017766).
- The launch also keeps the two pilots' numbers in the shell's mission parameters (+0x33e / +0x33f of HGPRM, - 10
  past 9). B06's continue (FUN_1013ee54, its second action 0x100df783) reads HGCAR's +0x142 / +0x144 (the slots'
  deaths): a dead wingman's pilot record's first i32 becomes 0, so the lists leave him out from then on.

## The gear editor (traced: HGSHELL FUN_1013fa9f, 0x100f267f, 0x100f4562, 0x100f2d9d) - src/garage.c

- Reached from the briefing's "build" (B05BILD: var 1 = 5, var 5 = 1, state 7); cancel goes to var 1's state
  (FUN_10014cdf), accept too after its actions: FUN_100f08c0 makes the gear name selector's gear the game's (the
  record's +0x14), before it 0x100fc12d, 0x100fb6b8, 0x100f15cf (the design's saving, not traced) - all behind
  0x100f2585, which first asks "Are you sure you want to accept this gear with such a low maximum speed?"
  (0x1023d720) when the design's top speed is too low (not traced). Clear asks "Are you sure you want to clear your
  gear?" (0x1023d828) through the confirmation popup (var 0x2b = 0, the answer in var 0x2a).
- The builder's picture numbers run 0x1e above the picture table's indices (0x16f -> B07TRSO*, 0x19b -> B07CLR_*,
  0x19f -> B07CNCL*, 0x1a3 -> B07ACCT*, 0x1a7 -> B07DETL*, 0x1ab -> B07DEL_*).
- The equipment table, 0x101afffc + id x 0xaa (470 ids, the GDF records' +4): +0 offered, +4 tech level (also
  0x101eec48), +8 type (0 torso, 1 engine, 2 head, 3 arms, 4 legs, 5 rifles, 6 rockets, 7 grenades, 8 missiles,
  9 bazookas, 10 energy), +0xc a code ("GA11", "W031HWRF"); the name at 0x101affa2 + id x 0xaa (the record's last
  0x50 bytes before the next). Ids 0..0x4f: the 16 gears' parts by type (0x00 North torsos, 0x08 South ...);
  0x50.. weapons, with Head / Torso / Arm variants for the Mammoth (0x98..) and Nose / Shoulder for the Naga (0x158..).
- The left list (FUN_100b2dac at B07BLIST, 11 lists): FUN_100b327c puts an item in its type's list; the category
  buttons (FUN_10076573 + FUN_100f11d7) set which shows (+0x24). Its area (5, 0x19)-(0xce, 0x173), the part's
  picture (rendered from its model, 0x1013804f) in the column 5..0x65, its text (font 9, 0xfe) in 0x70..0xce, an
  item as tall as its text or 0x91 (+0x12d).
- An item is added (0x100f267f) when the id is offered and its tech <= the game's level (FUN_1011238e(0)); its text is
  the name, "\n" and its statistics for the part's default options (0x10119e00: torso 6 / 10 / 11; engine option 0x2d
  with the record's HP; head bit 1 (option 35); arms 14 / 14 / 14 / 22 / 19; legs 24 / 24 / 24 / 29 / 32). The record's
  i32s at 0x101b001e + 4k + id x 0xaa, the id's weight at 0x101ef470 + id x 0xc, the options at 0x101c3824 + n x 0x98
  (+0 load, +0xc struct, +0x10 struct factor, +0x14 strength, +0x18 stealth, +0x1c speed, +0x20 max speed, +0x24
  sensors) and 0x101f0a78 + n x 8 (weight, load capacity). The texts (labels from the runtime strings 0x10258888 ...):
  - torso (0x1016c7e7): Strength +0x2e + options; Max Speed (+0x3e + options) x 6 KPH; Speed (+0x3a + options) x 6
    KPH; Armor +0x26; Struct (0x1011a245: +0x2a + the options' adds, times each option's factor, truncated); Stealth
    +0x32 + options + 0x1011a14e(armour, armour) (-3); Load weight + options' weights + armour + option 3's +0;
    Max Load +0x22 + options' capacities;
  - engine (0x1016ffc9): Speed ("+" when positive) (sqrt(HP) + option's speed) x 6 KPH; Armor; Struct HP, over 950
    950 + (HP - 950) / 50 x 10; Stealth the option's + 1 under 400 HP, 0 under 600, -1 / -2 / -3 under 750 / 950 /
    above; HP +0x36; Load weight + option's weight + armour;
  - head (0x1016da41): Armor; Struct +0x2a; Sensors +0x36 + options' +0x24; Stealth +0x32 + options'; Load;
  - arms (0x1016e571): Strength, Armor, Struct (0x1011a81b), Load, Max Load; legs (0x1016f0a1): Speed, Armor, Struct
    (0x1011ab8a), Stealth +0x32, Load, Max Load;
  - weapons (0x10170d53): Range +0x32, Power +0x2e, Ammo +0x3a, Salvo by +0x3e (0x1011b472: 0xf..0x12 4, 0x13..0x15
    3, 0x16 / 0x17 6, 0x19 2, 0x1a 3, else 1), Load +0x1e + armour, Clip the name of +0x36 (Standard, AT, HE, APDS,
    Energy, Particle at 0x102588a8 + n x 0x10).
- The parts (0x100f4562): by FUN_10111766 (game type 1 or 4: South), the side's 8 gears, each gear's torso, engine,
  head, arms, legs; the strider as one torso. The weapons (0x100f2d9d): refilled when the design's model changes
  (+0x6e, 0x10139067: gear.vdf 1, mammoth.vdf 2, naga.vdf 3), a list per model. tools/ref/gen_shell_tables.py reads
  the lists from the calls' pushed ids.
- A design is complete (0x100a703b) with a torso, engine, head, arms and legs, or the torso 7 / 15 (Mammoth / Naga).
- The gear name selector (FUN_100a041c) is the briefing's gear list class (FUN_1009a060).
- The middle panel is a 3D view (FUN_100a6bb5 on the view class FUN_100be960, its rectangle (233, 88)-(469, 461) at
  0x101e175a; created with the place (0, 50, 350) before any design) showing the design. The shell's 3D views take
  their materials from one set loaded at the start (0x1012b93c: 164 TLT files through 0x1012d2e2, then 163 MLT files
  through 0x1012d2fe; the lists in shell_tables.h), resolved as in the sim. Traced and checked against the original
  under Wine (the Hunter unturned and turned 91 degrees: the silhouettes match, the mean brightness within 1%):
  - The camera (0x10204500, the shell's PTR_DAT_102045e0): at the origin, unturned, zoom (+0x18) 1.0, aspect (+0x44)
    480 x 4/3 / 640 = 1.0 (0x10178ff3; read 1.0 from the running original). Per drawing (0x100c4a40 / 0x100c4588) its
    viewport is the view's rectangle; the projection (0x10056736): centre ((x0 + 1 + x1) >> 1, (y0 + 1 + y1) >> 1),
    focal length ((x1 - x0 + 1) >> 1) x zoom, x aspect for y; near = half width x 0.5 + 1.
  - The design's root object (a torso or a strider; FUN_100bec8a) is placed at its item's view place (0x101b0012 /
    0x101b0016, and 0x101b001a x 1.5 (0x101aa918): the Hunter's (0, 0, 330)) by FUN_1011d7ff, and turned 180 degrees
    about y when made (0x1011b5fd / 0x1011d8bd: it faces the camera). A quaternion turn (0x1003dcd4: degrees, half
    angles) becomes the matrix of 0x1003d83f, applied as M v + t (0x1003c8d0).
  - Each item's objects carry the slot-0 model of their ODF (0x1011c3a9 names it from the ODF's +0x15, 0x1011d8bd
    loads that WTB; POF / EYE / SOL ones are flagged 0x1000, not drawn): "gd11llft", where the sim draws "gd12llft".
    A grenade's record in the GDF is POF_HWLH; the view draws the grenade item's own model there (w181hwlh ...).
  - The light, set by the shell at start (0x1012b1e8 on the camera): a point light (+0x28 = 0) at (0, 10000, -3000),
    ambient (+0x2a) 45 (0x102478c8), intensity 128 (0x1020438c); the values read back from the running original.
    Per object (0x1003b3ca, 0x1003ba56) the light's offset from the object's place, light - t, is NOT turned into the
    object's frame (only a directional light is), so it meets the object's own vertices and normals: the light turns
    with the model. i = clamp(dot(n, l - v) / |l - v| x 128, -127, 127) (0x100480ac; the normals as stored, not
    normalized; |x| approximated by 0x1003e364 as the largest component plus a quarter of the other two); L = 45 + i
    when i > 0, clamped to 128; row = L x 255 >> 10 (a textured polygon's draw word, 0x10039900), clamped to 4..31;
    the renderer gets row << 3 (software: no | 7, 0x10035fff's caller) and the luma table FOG.TBL upside down
    (0x10035fff, the name copied by 0x1012d2e2's caller).
  - The shell draws in software (DAT_102595c8 = 0, read from the running original): the textures' XEL at their own
    size (GATOETOP's XEL is 64 x 64, its TEX 32 x 32), through FOG.TBL, in the screen's palette.
  - Turning: the screen's idle actions 0xe / 0xf (message 0x20, sent on every pass of the shell's loop) check the
    keyboard state (GetKeyboardState) and turn the design 7 / -7 degrees about y while Right / Left is held
    (FUN_100f1516 -> 0x100bf3e0 -> 0x1011d6eb -> 0x1004a555), unless a drag from another control is over the view
    (+0x9e: set by event 0xf, the mouse entering while captured, FUN_10027bea; cleared by 0x11) or it is empty.
  - The details and delete-piece buttons are drawn over the view.
- Entering (FUN_1013fa9f's actions run in index order, FUN_10027bea): var 4 = 0; then, var 5 set (the briefing's
  build): string 6 = the game's gear (0x10111eb0: the record's +0x14), the selector refilled (0x1009a38b), its entry
  of that name selected (0x1009b039), the game's gear = the selector's (0x10111e94), strings 5 / 6 = its display and
  file names, and the view loads string 6 (0x100f1706 -> the view's +0x4c, 0x100a9dd4 -> 0x100c0bf3). The category and
  the list's place stay from the last visit (the screens are built once; checked in the original: arms chosen, cancel,
  build again: arms).
- The gear lists (0x1009a38b, the briefing's and the selector): every item is added after the list's current one and
  becomes it (0x10026927); only when findfirst found a "*.GDF" in the folder (any: USERGEAR.GDF and the stock names
  too) is the list rewound to its first (0x10026dd8). So a game without a gear starts on the last stock gear of the
  list when the folder has no GDF (the Hunter, as the original shows), else on its first. The folder's GDFs come in
  findfirst's order (the file system's: by name on NTFS, as the port sorts them, upper-cased).
- The buttons by the design (actions 9 - 0xb and 0x1e, run on entering and after every event, FUN_10027e23; +0x48
  disables, +0x4c enables): details (0x101089a7) with a piece selected on a GEAR.VDF design; delete piece (0x101088de)
  with a piece selected; clear (0x10108b46) with a design; the categories (0x100f2d9d): an empty design leaves only
  the torso's, whose button is clicked (the torso list), a strider (MAMMOTH / NAGA.VDF) has no engine, head, arms or
  legs. The list is refilled (its place reset) when the design's skeleton (+0x6e) or the side changes.
- Building. The models are VDF skeletons in the game folder (GEAR.VDF, MAMMOTH.VDF, NAGA.VDF: text, "#VDF", nodes
  "user" / "pre" / "optional" <kind> <name>, nested; gear.vdf: 0 hips, 1..4 the armour plates, 5 legs group, ...,
  0x10 torso, 0x11..0x18 the torso weapons and their POFs, 0x19 engine, 0x1c head, 0x1e arms group ...). A GDF's
  parts are the skeleton's nodes in order (empty records for the empty optional slots), each a 0x70-byte header (+8
  the segment id, +0xc, +0x10 the zone, +0x14 the name "GA11TRSO", +0x54 next sibling, +0x78 first child) over the
  part's ODF: ODF +0xc..+0xf8 (the detail levels' models, the pivot at ODF +0xec) at +0x7c, and the ODF's links
  (count at ODF +0x124, up to 10, 0x48 bytes from ODF +0x12c: +0 used, +0x24 the offset, +0x30 a kind, +0x34 the
  child's segment id or for kind 2 +0x38) from +0x168. The k-th link places the k-th child: the torso's eight are
  its four weapon slots, the engine, the head and the two shoulders, in the skeleton's order. Checked: 1,348 of the
  archive's 1,506 GDF parts that have an ODF match it byte for byte (the rest: the POF points and two Gila legs).
  A component is the ODFs of the equipment's code (0x101b0008 + id x 0xaa, "GA11") with the part suffixes (TR* the
  torso: TRHP, TRLP, TRRP, TRLR, TRRR, TRSO as 0x1013281e builds its picture; EN* engine; HD* head; LA* / RA* arms;
  LL* / RL* legs). After the parts: the gear block (+0 version 2, +4 the name, +0x24 the equipment count, +0x28 the
  class) and the equipment records (0x6c: +0 zone, +4 id, +8 armour, +0xc options, +0x64 3), then the editor's own
  data (+0xd0 of the template; 146 or 164 bytes, not decoded).
- Saving (0x100fb719, behind accept): a stock design (or none) gets a new file: the design's name (string var 5) cut
  to leave room for a number counted from 0, '_' filling to 8 characters, ".GDF", the first name not in the folder
  (_access); any other design is written over its own file (string var 6). The GDF writer itself is the view's
  vtable +100 (not traced).
- A part's picture (0x1013281e torsos, 0x1013319a engines, 0x10132da5 heads, 0x10133416 arms, 0x10133d1d legs,
  0x10134291 / 0x101348aa weapons) builds a node tree in the skeleton's order from the component's ODFs (empty nodes
  for the rest), hands it to 0x1011c6c3 with the VDF and the type, and renders it with the record's +0x12 / +0x16 /
  +0x1a view (not done in the port).
- INFERRED: the model from the torso (the table's VDF fields are filled at run time); the selector starting at the
  game's gear and the torso list first; the view's camera, light and true-colour textures (src/modelview.h).

## Missile lock (traced: 0x100bc861, 0x10021a8d, 0x100ba550, 0x10006672) - combat_seeker_tick

- Each tick (gear block +0x560 bits, +0x4d8 a timer): unless a kind-2 vehicle (or kind 3 of the player's) with a lock
  skill (+0x1e4) is already locked, 0x80 is cleared; with no guided weapon selected (+0x86 bit 0) or no target
  (+0xec, not 0x1000 / 0x100) 0x8000 and 0x40 clear. The band: the weapon's +0x4c < distance <= +0x50 (the vehicle's
  +0x54.. to the target's position kept at +0xd8..); the cone: the target's bearing (+0xe4) less the heading (+0x64,
  mod 360) less the torso twist (+0x70). Classes 1 and 9 scale that twist by 1.5 / ((the eye's +0x18 - 1)
  × 1.5 + 1), except for a model whose root name begins with S (0x100bcae4). The difference must stay within 16
  degrees (wrapped +-180), and the elevation (+0xe8 + the gear's +0x1c, mod 360) within 16; weapons with +0x86 bits
  0x21 need only the band. In: 0x8000; the first such tick sets 0x40 and the timer 0x16a; later ticks count it down
  and at < 1 (or at once with the vehicle record's +0xc0 bit 0x20 - no GDF sets it) set 0x80 (locked). Out: 0x8000
  clears; with 0x40 the timer counts up and past 0x169 0x40 clears.
- Firing (0x100ba550): a guided weapon's slot takes the vehicle's target (+0x18 / +0x1c) only when 0x80; else 0 (the
  shot flies unguided). The AI (0x10005570 / 0x10005a87 / 0x100075e2 / 0x1000784d -> 0x10006672) sets 0x80 when
  rand % 100 < its +0x1e4, always for vehicle kinds 5 and 8.
- The steering function (0x1001aec9) resolves the 0x400 target kind via the GT object table (0x1009e9a0).
  Destroying the target clears the lock. The port carries the selected target with each burst, including a
  single remaining round, and shares it with peers that understand the optional WE fields.
- Tones (0x10021a8d, the cockpit view only, the gear running, state +0x4f0 == 2): AFXHDMLD (pan -5000) once 0x40 is
  set without 0x80; AFXHDMLG (pan 5000) once 0x80 is set with the selected slot ready (+8 == 1).
- Reticle (0x1005413c): a guided weapon shows HNRMISLE unlocked, the next shape (name index 61) locked.
- Arming (the shot's +0x82): 0, except for weapons with +0x86 bits 0x21 (the guided mortars, 0x61): 0x100af2a0 at the
  firing, the time the launch velocity's parabola (a = -0.0296 x gravity / 2) takes to reach the target's height,
  (-vy - sqrt(vy^2 - 4 a h)) / 2a, the other root if negative. 0x100191d7 steers (0x1001aec9) only while +0x82 < the
  shot's age (+0x30, counted up by the ticks).

## Mission end (traced: 0x1003ad72)

- When the player's group is decided (0x10131968) or its gear is lost (0x10148e1c), "Exiting Mission Area..." shows
  (0x1536 ticks) and the sim ends 0x16a ticks later (0x1014a558); the gear's loss also switches to the outside view.

## Effects (traced: 0x1001b3a1, 0x1001c40d, the loader 0x100c1152) - src/effects.c

- The pool: 0x107b97a0, 0x100 entries of 0x2c bytes (+0 the object, +4 a followed vehicle, +8..+0x10 the place,
  +0x14 ticks left, +0x18 running, +0x24 the effect type, +0x28 the owner), filled at load from gearsht1.BWD's HGXP
  records (included by every mission's scene). A record: data +4 the type (i16, 0..0x4c), a list of object ids, the
  count (i16, 25 bytes from the end) and the model's name (23 bytes from the end). gearsht1's: 0x0b wgchunk0 x15
  (debris), 0x16 wxnukeit x5, 0x17 wxmgnmzl, 0x1a wxrckmzl, 0x1e wxcanmzl, 0x4c wxnagmzl (muzzle flashes, x20 / x20 /
  x20 / x10), 0x24 wxgdeath x10, 0x2a wxexplod x20, 0x2c wxgrexpl x20, 0x2f wxflamob, 0x31 wxbldgex, 0x32 wxbgbldg,
  0x34 wxsmfire, 0x35 wxsmokec (x10 each), 0x49 wxrgntrl, 0x4a wxcnnhit, 0x4b wxlashit (x20).
- The models are one quad (two crossed for the muzzle flashes) in x / y, its base at the origin for explosions,
  centred for others (wxcnnhit +-107, wxgdeath +-520; wxexplod 0..590 high), labelled with gearxpl1's animated materials
  (LASER HIT, CANNON HIT, EXPLOSION -> EXPLSION WXEXPL01..14, GEAR DEATH -> WXGDTH01..27 ...; patch 1.2: below).
- Starting (0x1001b3a1, after the kind's remap): the effect table's +0x10 / +0x14 (every entry has +0x14 set) send it to
  the pool: among the type's entries, a free one is taken; running ones within 500 (0x100eb490) count, unless the
  table's +0x28 has bit 1 or the type is a muzzle flash 0x17..0x21 (0x4c counts): any at the low LOD quality
  (0x101244f8 == 2, F-key 0xab), three at the high (the default 1), and it doesn't start. No free entry: return, no
  sound. Its life = the table's +0. Flags +0x28 bit 0: it follows the struck vehicle when there is one, else its life
  is 0xb5 ticks. Muzzle flashes (0x17..0x21, 0x4c) with a vehicle given (0x1001b372's second argument, from the
  shot step 0x100ba550) are fixed to it (0x100bd13f); others are placed and turned (0x1009556a, the caller's
  angles: 0).
- The vehicle branches of kinds 5, 0x3b, 0x3d..0x48 lower the effect's y by 300 (0x100eb4a8); ground hits (flag
  0x400) of kinds 0x3b and 0x3d..0x48 within 2000 of the eye shake the view (0x100382fb(0xd, 0x5a, 0x32)).
- Splash (0x1001c40d, each frame before the lives count down; the table's +0x18 set, e.g. 0x24, 0x2c, 0x2f, 0x34,
  0x16): a radius (0x16: (life - left) x 4, also a flash the first frame; 0x2c: (life - left) x 16; else the model's
  bounding radius, +0x8c -> +0x50) and a power dt x the table's float +0x20. Vehicles (0x1001c75c, only with the
  option byte 0x1014a564 + 2 or for 0x2c / 0x2d): not flagged +0x560 0x100, origin within their +0x53c (a gear's
  standing height, the sole's -y, 0x100c1152) + the radius: a shot struct with power (u32) __ftol(dt x power),
  multiplier 0.1, chip 0, mode 1 on zones 2, 3, 4, 5, 6, then power >> 2 on zone 1 (0x1005c1f8). Structures
  (0x1001c96a): not destroyed (&4), bounding sphere within its radius + the radius: 0x1001cc6c with the power (its
  hit points less __ftol), destroyed -> the structure's explosion at its centre.
- Ticking (0x1001c40d): a followed vehicle's place, 300 lower, each tick; the life counts down by the ticks gone; at 0
  the object is taken off and the entry freed.
- Kinds' effects when fired (the weapon's +0x18, 0x100ba550): 0x17, 0x1a, 0x1c, 0x1e; a vehicle of kind 9 0x1e,
  one whose model name starts 'S' 0x4c (unless 0x1a).
- A vehicle's death (0x100533d2, state 4 of 0x1002b87a / 0x10060491): 0x24 at its origin, then for 0x712 ticks, each
  tick 21%: at a random offset (the normal table 0x1018e5a0, sigma 1024, halved), 60% kind 0x3e (no pool: nothing),
  else 0x10b (debris, 0x1001ce0a). A structure's (0x1001cc6c): 0x24 (its flags bit 0 or class 0xb0), 0x16 (bit 1),
  else 0x32. Other vehicles (0x1002b87a) start the burning without the 0x24.
- Debris (0x1001ce0a: n chunks, 4 for 0x100 / 0x200, 16 for 0x1000, else 8): free type-0x0b entries, life 1810
  (0x1011bbfc), each given a body (0x1001e690: 0x107f74a0, 0x80 x 0x30; gravity -0.0296 a tick squared) with
  (0x1001e76f) velocities N / 1024 x 4 (y: (N + 0x400) / 1024 x 4) and turn rates N x 0.5 / 1024, N from the normal
  table (0x10089da0: 30 rand()s summed, scaled to deviation 1024). Its flight (0x1001ef21): the bounding sphere's
  centre less half its radius against the ground; meeting the ground while still rising takes the chunk off;
  falling slower than 0.5525 a tick it rests; else it bounces (vy / -4, half the time vy halved again and vx, vz
  reversed and halved; the turn rates reversed and halved).
  Each tick the chunk turns by its rates (0x100955b7, order 0): the turn's quaternion is Z(wz) * (X(wx) * Y(wy))
  (0x10052fcb; 0x10052e3e builds an axis-angle quaternion in degrees, 0x10052ebe is the Hamilton product), multiplied
  in front of the chunk's own (q = E * q). As matrices: m = Rz Rx Ry m.
- Facing the eye (0x10037fcc, once a frame): every object of render type 0x10, 0x20 (the effects: the HGXP loader sets
  it, 0x10095980(obj, 0x20)) or 0x60 that is shown is turned about y to yaw = atan2(eye x - x, eye z - z) (0x1006f4ee,
  degrees), pitch 0 - its +z face towards the eye's position. In view mode 4 (0x1018ea7c) they get yaw 180, pitch -45.
  Muzzle flashes fixed to a vehicle get render word 0xff9f instead (not turned).
- The texture sequence: an HGXP record names a sequence slot (+10); starting an effect resets the slot to frame 0
  (0x1000204c) and sets its mode from the effect table's +0x1c (0x10001ffe): 1 loops (0x2f, 0x34, 0x35), 2 makes
  one pass (the rest). The slots step every 0xb5 / rate ticks (0x10001725; the rate from the MLT, 0x100bef4c, integer
  division); a mode 2 slot that wraps stops (mode 0, frame 0), and a stopped slot hands back no texture (0x100021e1),
  so the effect's polygon is no longer drawn. The slot is the record's: every effect of a type shares it.
- Drawing (MLT type 3 polygons, draw kind 0x3000, any object): the shading step (0x10026610) passes the word through
  unlit (unless the night-vision mask 0x1011fa40 is set, 0xb00: then lit as kind 0x1000); the render switch
  (0x1008bd80) sends it to 0x10086fb0 -> 0x1008700c: u / v each put at 0.01 or 0.99 by which side of 0.5 they are,
  +0x18 = 0xff000000 (no fog), then 0x10001513: colour the view's tint (0x10118198..a0: white, green 0x4b ff 4b in
  night vision), intensity 0x80 in software (table row 16) or 0xff in 3D, alpha byte (+0x17) 200, render mode 2.
- Patch 1.2 retextured the effects (gearxpl1.mlt / .mlu in Patch\: EXPLOSION -> FXBOOM00..04 and so on, rate 12),
  TEX only. The software renderer loads XEL only (0x1000189d / 0x100021e1, type string 0x1011fd48 "XEL") and draws
  nothing for a texture without one; the port draws the TEX there instead.

## Structures (GT chunks; the GT branch of 0x100c1152, 0x1001cc6c)

- GT, inside a BTAG: `+0` the OBJ it is, `+2` the OBJ shown once destroyed (the 'oa' model), `+0x10` hit points
  (32000 or 0: can't be destroyed; negative: |hp| and a flag), `+0x12` the target mask, `+0x18` its name. Kept in the
  object table at 0x107f2540 (0x50 bytes each: `+0` flags, `+0xc` hit points).
- A shell striking it takes the shell's power off its hit points (polygons flagged 0xb0 destroy it outright); at 0
  it's destroyed (0x1001caf9 -> 0x1009db64 swaps the model): 0x1009d8f2 links the OBJ to the 'oa' one and hides that
  (0x800); the swap shows it, children following their parent (0x1009dc4d). Only the first (obj, alt) pair counts.
- Its explosion (0x1001cc6c): a negative hit points value sets flag 1 when |hp| is odd, 2 when even (0x100c1152); flag
  1 explodes as effect 0x24, flag 2 as 0x16, neither as 0x32 (an 0xb0 polygon's kill: 0x24).

## The story's progress (traced: HGSHELL 0x100df8e4, the debriefing) - src/front.c front_mission_over

- stat 11 = stat 12 (the mission played). A story game (0x1011178a: type 2) with HGCAR `+0x10` = 2 (success): stat
  10 (reached) + 1 when it equals the mission played and is below 0x20; then stat 12 + 1 while below stat 10.
  Otherwise 0x100bae59(1) (the failure path).

## Vehicle slots (traced: 0x100c540d / 0x100c546b -> 0x100425c9)

- A vehicle's `+0x10` (its slot, what 0x1000edfa looks up for the squad's mates) is its group's count of vehicles so
  far (group table 0x107c8ee4 + group x 0x6c), counted up as the GPS chunks are read; the first class 2 / 8 vehicle
  (the 0x1010b5a8 record's `+0`) of the player's group (0x10110e58, set by the player's GPS, `+0xe` = 0) takes slot 4
  instead, uncounted.

## Destroyed zones by class (0x1005ab68)

- The head (1) destroys classes 1 / 9 (gears, infantry); any other vehicle only loses the part (0x100964e4). Zones 2
  and 7 destroy 3, 4 and 1, then fall into the default (the vehicle destroyed unless its state is 4 / 5). Legs: +0x500
  = 0 (stopped) for all; gears and infantry fall (0x562 bits 4 / 0x400) and crawl.

## The view (0x1003719d)

- 0x101316ec is the view: command 0x14 toggles 0 (the cockpit) and 1 (outside); 3 is 0x1001ca8a's camera. The impact
  effects' sound rule (quiet unless the player is struck) reads it as the cockpit view.

## The AI: engage test, fire control, speeds (traced: 0x1000a223, 0x1000a52e, 0x100ac524, 0x100a7e40, 0x10005300 / 0x10005a87 / 0x10005570, 0x10006672, 0x1000b9d3) - src/units.c

- GPS record (q = chunk data) to vehicle (0x100c1152 copies q+8 .. q+0x17 to +0x184; 0x1000a223 unpacks): q+8 byte
  -> +0x1b2 (0 read as 1, then + 1: the decision range), q+0xa / 0xc / 0xe u16 -> +0x1ce / +0x1c6 / +0x1ca (x 100,
  0 read as 250), q+0x10 -> +0x1b3 (0 -> 1), q+0x12 -> +0x1b4 (a mode 0 / 1 / 2 -> +0x1d8.. in 0x1000a52e), q+0x14 ->
  +0x1b5 (the skill row, 0 -> 5), q+0x16 -> +0x1b6 (the voice). The shell's USERSTAR records leave them 0.
- The skill table (0x10107c0c -> 0x10107b08, rows of 0x1c, 0x1000a52e): +0 a pointer (gears only), +4 a range
  (+0x274; 15000 if 0), +8 (+0x1be), +0xc a heat percentage (+0x1e0 = (int)(v / 100 x 65)), +0x10 the lock
  percentage (+0x1e4), +0x14 (+0x1ec), +0x18 (+0x1f0). Rows 0..8: range 0 / 20000 / 20000 / 15000 / 15000 / 25000 /
  15000 / 25000 / 30000; +8 0 0 1 2 2 0 0 0 0; heat 75 75 100 75 75 75 80 75 75; lock 25 25 15 25 60 100 85 25 35;
  +0x14 only row 3; +0x18 rows 6 and 8.
- The engage test (0x100ac524, single play): 0x100ac328 - the player, of another side (0x10042b07), within 15000
  (0x1010370c), and 0x1000510e(player, this): the player's facing (+0x64 + torso +0x70) within 90 degrees of the
  bearing (outside 90 .. 270 of the difference + 360) and the ray along the player's aim (0x100bcf44: from its +0x48
  node, 150000 long) striking this vehicle first, or nothing while the player's target (+0xec) is it; else
  0x100ac1e0 - a vehicle from its attackers' list (0x100ac127, +0x208) that targets it (+0xec or +0x1a6), within
  15000, whose own aim ray (0x10004d60, gated the same way) strikes it first or nothing.
- The attack state (0x100a7e40): the turn (0x1000d679) = 819.2 x (the bearing - the heading) / 45, held to +-819.2
  (the control's +0xc, of 1024); the throttle (0x1000d2bd, control +8 in 1/64 units) toward the middle of the selected
  weapon's band ((+0x4c + +0x50) x 0.5, 5000 with none: 0x100a7d9b): beyond twice it 1/64, from it to twice it
  0.0125, nearer 0; classes 2 / 8 always 1/64; turning harder than 45: 1/64 - |turn| / 1.5 / 65536 (at least
  0.0015625); heat above 65 halves it; below 0.0015625 0. Skating / crouched gears take other values (0.0039 ..).
  A gear that didn't fire and whose aim ray is blocked heads for min(+0x274, 4500) + 50.
- The fire controller (0x10005300: +0x1f0 0 -> 0x10005a87, else 0x10005570): at +0x1ba's tick, k = rand(+0x1b2)
  (0x10089e69: a 127-entry table of the C library's rand()), +0x1ba = now + k x 11; it pulls the trigger (control
  +0x26, or +0x28 with +0x1be) when the selected weapon is in range and ready (0x10005ef1), k = 0, the heading error
  (halved for classes 1 / 9) within the window and the pitch within 10 (5 / 10 for 0x10005570), and the aim ray
  finds the target (0x10004d60). 0x10005a87's window (0x1000536e): atan2(target's +0x53c, distance) held to 3 .. 10
  (10 within 100), x 1.2 for a gear's hand weapon (+0x5fb, the kind 10 one), else x 1.5 for a guided one;
  0x10005570's is 1 and it leads the target (0x100066ea: n = (int)(distance / (shot speed - the target's speed
  toward it)), used when n is within the shot's life; the point = position + velocity x n). The heat limit
  (0x10006473, the +0x1be selection: an AI weapon whose heat +0x44 would bring +0x4e8 to +0x1e0 isn't chosen; heat isn't modelled). Firing a guided weapon rolls the
  lock (0x10006672): rand(100) < +0x1e4, or classes 5 / 8 always.
- Shots and sight checks follow the posed eye and current tilt, including the aim-distance lag from 0x100bcd98.
  The AI's torso twist (control +4, 0x1000d61d -> 0x1000f705) and pitch (control +0, 0x1000d64b) track the target
  through the movement lags. Beams follow that ray each frame.
- Group leaders (0x107c8ee0 + group x 0x6c): the GPS leader (0x10042603); a destroyed leader (0x10059e9d) or none
  (0x100429f6) gives way to 0x1000b9d3: the first member in the group's list (0x1000fe66: not flagged 6) that isn't
  the old leader.
- Version 1 vehicles' top speed (0x1004f86d's sums, 0x10050db8): speed points S, cap M over the records: kind 1 by
  id 0..5 M + 3 / 12 / 9 / 10 / 8 / 8, S - 0 / 10 / 15 / 14 / 25 / 30 (others M + 3); kinds 0x1b..0x1f by id 0 / 1 /
  2 S + 1 / 2 / 3, M + 2 / 3 / 6, per option int (+0x14 .. +0x60) 2, 7, 0xc, 0x11 S + 1 M + 1; 4, 9, 0xe, 0x13 S + 1
  M + 2; 5, 0xa, 0xf, 0x14 S + 2 M + 1; 0x1a, 0x1b S - 1 M - 1; kind 0x20 S + (int)sqrt(+0x64, or +0xc if 0).
  Points = S held to 1 .. M, + (int)(points x 0.2 / 0.15 / 0.1) for header +0x38 bits 0x10 / 8 / 4; x 47.1744.
  E.g. infantry 5 (235.9), the Antelope / Orca / Redjacket 12 (566.1), the Aller / Hun 10, landships 1.
- The internal multiplier (0x1004e4cc) is for the vehicles whose group (+8) is the player's.

## HUD: windows, radio menus, message bar (traced: HGSIM 0x1007629f, 0x10075dd0, 0x10020d48, 0x100636da, 0x10062baa, 0x10069f10)

- Window rectangles at 640 x 480 (0x1007629f then 0x10075dd0: frac = (v << 16) / 319 (x) or / 199 (y), pixel =
  frac x 639 (or 479) >> 16, rounded by bit 15): window 13 (DISPLAY_OBJECTIVES) is (20, 241) - (521, 479), window 15
  (244, 31) - (517, 166), window 0 (44, 22) - (198, 166), window 14 (244, 0) - (517, 233), window 20 (10, 445) -
  (168, 479), window 24 (26, 0) - (232, 221).
- Hot spots (0x1010c160) are 16.16 fractions of the window's size (0x10076149: frac x (x1 - x0) >> 16, rounded);
  0x10020d48 copies them to 0x107f1d60 and the window object keeps them as its text position (+0xf0, 0x1001e5c5).
  Window 13's is (0, 0): DISPLAY_OBJECTIVES' text starts at the window's corner.
- The message box's text position is its own (0x10040bd1: +0xb4 / +0xb8 = 0xa3d / 0xccd of window 14 = (11, 12));
  0x100b26e6 draws the current objective there whether a menu is open or not (0x1014cb0c only slides HNMSGBX1).
- Underline (0x10076a77): a line one font height below the text's y, from x to x - 1 + the glyphs' widths.
- Radar clip (the radar mode record's +0x80 = 0x1011eff8[4] = 0x10077c95, set by 0x100875c0): window-relative
  dx = x - ((w + 1) >> 1), dy = (int)((y - ((h + 1) >> 1)) / camera aspect (1.0)); drawn while dx^2 + dy^2 <=
  ((w + 1) / 2 - 1)^2 (w = 154: 76). The view lines (0x10088be7 -> +0x88 = 0x10077e2f -> 0x10077fc6) end on radius
  (w + 1) / 2 - 2 = 75.
- Nav label (0x10054ae9, in view): the marker (0x1005675d) at the projection (x, y); the text at ((int)(x + 20),
  (int)(y - 45)) (0x101011fc = 20.0, 0x10101200 = 45.0), "Way Point:" line in 0x1c, the range line a font height
  down in 0x0f; the box (0x0c) from (tx - 2, ty - 2), width max(text widths) + 2, height 2 x font height + 2, and a
  line from its bottom-left to ((int)x, (int)y - 10). When the nav's projection is within 30 pixels both ways of
  0x1014cab0 / 0x1014cab4 (the target's projection, written by window 12's draw 0x100acc00), the label goes to
  window 20 like an out-of-view one: lines at (0, 0) and (0, 15), both 0x0f.
- Radio menus (0x100636da, layout 0x10062baa; records 0x1011cbe0[14]: 1, 2, 7..10 the squad mates' channels, 3 the
  mission channel, 5 the escape screen ESCAPSCR, 6 another): record +0 window rect (window 15 for the channels), +4
  flags (0xa: 8 = the exit item stays in place, 4 = a border instead of the title's underline, 0x20 = fill 0xf0,
  0x10 = the background rect moved with the window), +0x10 / +0x14 a background shape, +0x18 its rect, +0x20 the
  selection marker, +0x44 / +0x48 the font (DAT_107ca7e0), +0x4c colour, +0x50 the selected item's colour, +0x54
  rows, +0x60.. 16.16 positions: title (+0x60, +0x64), marker (+0x68, +0x6c), number column (+0x70, +0x74), the
  handler's column (+0x78, +0x7c), +0x80 the item list {state, title, ?, count, selected, ...; items of 5 dwords:
  type, text, handler, its record, action}. 0x10062baa: a row = 0x10000 / (rows + 2) of the window's height; the
  title's y half a row, the columns' y two rows. The channel menus: flags 0xa, colours 0x0f / 0x0f, 8 rows, every x
  0.05: in window 15 the title at (258, 38), rows 13 high from y 58. Items: the number (itoa) unless a spacer (type 3);
  the exit item (type 2 / 6) is 0 and restarts the count; the text at the number column + 2 x width('0') +
  width('.'); 27 characters or more (0x1011cbd8 = 25 / 27 by resolution) break at 28 if a space there, else after
  the last space in the first 29, the rest at (int)(y + font height / 1.5); then the handler (0x10064a52) draws its
  value string at the handler's column. The mission channel's items: 5, 3, 5, 3, 5, 3 (three entries, each with a
  spacer row); a squad channel's: six entries and the exit item.
- Message bar (0x10069f10 / 0x1006a0ec / 0x1006a27f): two slots (0x1011cf18, 0x3c bytes: text, x / y position,
  active, priority, end tick, font name, "HMESSBAR", rect). The rect (0, 0) - (1, 1) of the screen is scaled about
  its centre to HMESSBAR's size (frame +0: height - 1, width - 1 = 19 / 639) and moved to the left edge, slot 0 to
  the top ((0, 0) - (637, 18)), slot 1 to the bottom; the text at (0x28f of the width = 6, (height + 1 - font
  height) / 2) in colour 0xfe over the bar. 0x1006a0ec(text, font, ticks, priority) takes a free slot, else the
  lowest-priority one at or below the new priority; "Exiting Mission Area..." 0x1536 ticks at priority 100.
- Objective announcements (0x10067cfc): the "<text> <completed / failed>" string is built and only has its spaces
  squeezed (0x10066980); it isn't shown - only the voice plays.

## Vehicle models (GDF skeletons) - corrections

- The part's `+0x10` in the file is not used: the GDF loader (0x1004c830 -> 0x1004c8c4) overwrites every part's `+0x10`
  with 0x1003cd60(`+8`), the segment type's zone: 1 / 2 / 0x42 -> 2; 3 -> 1; 5..8 / 0x5e -> 4; 0xd..0x10 -> 3;
  0x16..0x18 / 0x3d / 0x3e / 0x4c / 0x4d -> 6; 0x1b..0x1d / 0x3f / 0x40 / 0x4e / 0x4f -> 5; 0x20 -> 7; 0x21 -> 14,
  0x22 -> 16, 0x23 -> 13, 0x24 -> 15, 0x26 -> 11, 0x27 -> 9, 0x29 -> 12, 0x2a -> 10, 0x2c -> 8; everything else 0
  (forearms, hands, feet, 0x43 roots ...). The object keeps it at `+0x26` (0x10003d7e), and a hit takes the struck
  object's `+0x26` as the zone (0x100191d7, 0x10018a9c -> 0x1005c1f8). Zone 0 stops the shot and does no harm
  (0x1005c1f8 takes zones 1..0x11 only; zones 5 / 6 only on classes 1 / 9).
- A destroyed zone takes its part away with everything under it (0x100964e4 / 0x10096474: the node whose object's
  `+0x26` is the zone, its children with it).
- A guided shot's strike (0x8000, within 100 of its target) takes the vehicle model's `+0x8c` object, the root part's,
  and its zone (2 for the gears' hips and the vehicles' 0x42 bodies; 0 for the 0x43-rooted ones: no harm).

## Weapon mounts (0x1004f86d, 0x1004e6a0)

- Both versions find a weapon's mount by name (0x1004dfa3 on the model) into the vehicle's ten mount slots (+0x498):
  version 2 by the record kind 8..16 ("POF_AWLA" table), version 1 by the record kind's zone: 0x21 pof_twlu,
  0x22 pof_twll, 0x23 pof_twru, 0x24 pof_twrl, 0x26 pof_awla, 0x27 pof_awra, 0x29 pof_hwlh, 0x2a pof_hwrh,
  0x2c pof_ewen (strings 0x101182e8..0x10118348). A missing one is reported ("the POF seg %s is missing") and the
  slot has no mount.
- A weapon fires from its mount object's world place (0x1009518b) on the posed skeleton; the arm pose that raises a
  hand weapon is the animation's (not traced).

## Beams (0x100baf31, 0x10018a9c)

- A beam takes one of 0x14 slots (0x107b7ce0, 0x156 bytes): `+0x48` live, `+0x34` life = the weapon's `+0x5c` less
  the weapon slot's `+0x10`, `+0x3c` the mount object, `+0x8e` the type, `+0x70` power (+ the slot's bonus, + 2 with
  the vehicle's 0xbd3 bit 0x400).
- Once a frame (the shots' update, 0x10018xxx loop) each live beam: age += the frame's ticks, life -= them; life
  below 1 ends it. Kinds 4 and 6 (rail guns, particle accelerators; kind = the table's `+0x10`) end after this test,
  kind 2 (lasers) last their life. The ray: from the mount object's place now, along the vehicle's aim now
  (0x100bcf44); the scene test (0x100229d9) - a struck vehicle part within the weapon's `+0x50` takes the damage on
  its zone every frame (0x1005c1f8), counts in the statistics, shows the effect (0x1001b3a1, vehicles only);
  structures (object flag 0x200) take its power (0x1001cc6c).
- The port tests the laser ray and applies its damage at 60 pulses per simulation second. Rail guns and
  accelerators still test one ray per shot. The ray on a LAN peer follows the latest received aim point when present.
  Beam effects start when their first ray resolves. Terrain intersections use the drawn ground triangles.

## Radio queue priorities (0x10016aa0, 0x10016080, 0x10007abc)

- The priority / limit table 0x107f9780 (8 bytes by sound id) is filled for 0x2c ids from 0x10108d08 (id, priority,
  limit), the rest -1. Sound ids are the name registry's slots (0x10835204, 0x14 bytes, reference-counted), handed out
  in the order names are first used: which names the 0x2c entries reach depends on the run.
- A message duplicating a waiting one (same names) is dropped when its limit is -1, else once `limit` such are
  waiting.

## Shots in flight: their models (traced: 0x100c1152 HGBT branch, 0x100bb425, 0x100bd1e7, 0x1001aec9, 0x100191d7)

- Projectiles are scene objects. gearsht1 (in every mission's INCL tree) has one HGBT chunk per shot kind (the
  weapon's `+0x10`, 0x38 .. 0x48): `+0` i16 the last OBJ index, `+2` i16 the kind, `+6..` the OBJ indices (a pool:
  40 for 0x38 / 0x39, 20 for the others), the model's name 29 bytes from the chunk's end (wstracer, wsbtracr,
  wssshell, wslshell, wsshotgn, wshgrnad, wsmrockt, wsmissle, wssmortr, wsmortar, wsgrnade, wslgrnad, wslrockt,
  wshrockt, wslbazok, wsmbazok, wshbazok). The pool is the shot table 0x1078d0e0 (0x200 x 0x156; `+0` kind, `+0x3c`
  the object). 0x100bb425 fires only if its kind has a free entry.
- As fired (0x100bd1e7): the object is turned by 0x1009556a(-asin(dy) x 57.2958, atan2(dx, dz), 0, order 1), the
  quaternion Z(0) * Y(yaw) * X(pitch), put at the mount, then (unless the weapon's `+8` has 0x40) moved ahead along
  the aim by the model's radius (`+0x50`) x 2 (0x101037f4). After that only its position changes (0x100951d7); a
  guided shot is turned each tick along its motion (0x1001aec9: order 0, Z(0) * X(pitch) * Y(yaw); yaw 0 for
  weapons whose `+0x86` has 0x20 and 1).
- Kinds 0x38 / 0x39 also make a glow (0x10084362: a particle of type 0xc, size by distance, hidden when the scene
  test 0x100229d9 says the eye can't see it); missiles 0x3d / 0x3e / 0x42..0x45 a smoke trail (0x10082556, or
  0x100805dc with `+0x86` & 0x40); 0x3f, 0x40, 0x41, 0x46..0x48 0x100805dc. These and the beams (0x100baf31: 15
  particles per beam, 0x1007b956 kind 2, 0x1007a0a6 kind 4, 0x1007acf3 kind 6) belong to the particle engine
  (0x10079c54, types at 0x1011e6f8 + n x 0x1e, meshes built each frame), not traced.
- Shot handlers per tick (0x10019xxx loop): `+0x30` counts up, `+0x34` (life left: the weapon's `+0x5c` less the
  slot's `+0x10`) counts down; `+0x4c` (the weapon's `+0x76`) 0 -> 0x10019f1d, 3 -> 0x100191d7. In 0x100191d7 a shot
  striking an object (scene test) by its flags: 0x100 a vehicle (the hit); 0x800 (ground tiles) flag 0x400, x / z
  speed halved (2.0, 0x100eb484), y reversed and halved, the spray 0x1008514d(.., 2, ..); 0x400 flag 0x200; 0x200 or
  none: x / z reversed. It ends (0x1001b224, the impact) only when its life is out or a vehicle was struck - such
  shots bounce.

## The scene test (0x100229d9)

- For a segment longer than 0x100eb4f8 (0): every scene object and its children (the lists from 0x1028c960) except
  the firer's own vehicle (flag 0x100 and `+0x24` = the firer; -1 tests all) and hidden objects (`+0` & 0x800),
  each by its polygons (0x10022beb -> 0x10004813 / 0x10023199, child models through 0x100046de); the nearest hit
  wins. Shorter: the ground alone (0x10022890).

## Cover points (0x100275db, 0x100274d8, 0x10027234; the search 0x100279a3)

- Built from the scene: objects whose flags (`+2`, the OBJ's `+0x34`) & 0xf0 are 0xd0 (kind 1) or 0xe0 (kind 2), at
  most 200, 0x44 bytes each (0x107ee7e4, count 0x107ee7e0): `+0` kind, `+4..` the object's position, `+0x10` taken,
  `+0x14` by whom, `+0x18` the object, `+0x20..` the point: the position plus the mean of the model's points as
  stored (x 1.0, 0x100eb544).
- The search: the free points (`+0x10` = 0) within the given distance, sorted nearest first (qsort 0x100dc1d0, by
  0x1002795f).
- The squad order "get to cover" (0xf, 0x1000f0f4): searches within 30000 of the mate; none -> refused (0x1000,
  reply code 0xb); else the target is the vehicle the mate is already engaging (states 2 / 3 with a 0x200 target),
  or the player's current target if hostile, or the nearest hostile vehicle (0x1000d1ca's distance, `+0xd4`);
  reply code 9.

## The cockpit eye (0x100c4b81)

- The eye is the skeleton's "eye_hdhd" part (0x1004dfa3 searches the part tree by name), kept at the vehicle's
  `+0x48`; the standing height `+0x53c` = -(the "sol_llft" sole's y) (0x100c4b7b), `+0x520` = root y - sole y. The
  part rides the skeleton's animated pose, which isn't traced: the Hunter's measured 171.3 vs its part's 155.6 at rest.

## Effects' vertex alpha

- DX5DRAW never sets render state 0x15 (the texture blend), so Direct3D 5's default MODULATE applies: alpha from
  the texture when it has one. Every texture is a 4444 surface (0x10005690), so the sequence polygons' vertex alpha
  200 (0x1008700c) changes nothing; the texel's alpha blends (render mode 8).

## The AI: combat state machine (traced: HGSIM 0x1000a811, 0x1000cb8f, 0x100a58c0 and its states, 0x10089e69) - src/units.c

- No AI files: the GPS record's AI name (`+0x25`, "mmb00std" ...) is copied by the loader (0x100c40a8, into a local)
  and never read again; the one "mmb00std" string in HGSIM is the network default record's.
- The AI runs once a frame (0x1000a811: +0x198 against the clock). A vehicle's mode (+0x1a2) picks its function in
  0x10107d90: 0 0x1000cb29 (stop), 3 0x1000cf4d (the combat AI, 0x100a58c0), the rest 0x1000cb8f: 2 attack (close
  to 0x1000d1f1's radius of the point: a vehicle 100, a waypoint its +0x10 - 3000 for 0x100af430's -, at least 100;
  fire), 4, 5 formation (0x10010aa3), 6 .. 8, 0xd flank, 0xe scout (no firing), 0xf cover. 0x1000e7c9 (vehicle,
  mode, point) switches modes (entry work in 0x1000d9de: 0xd makes the flank waypoint beside the target, square to
  the player -> target line, at the player's distance, either side; throttle full). Orders (0x1000f2b0): attack 2,
  defend 7, flank 0xd, scout 0xe, cover 0xf (0x1000f0f4), formation 5. 0x1000adb8 (the engage test, unless +0x1aa
  bit 0) puts a vehicle and its group in mode 2 on what it found. The rule lists that switch modes otherwise (+0x16c
  from +0x170 .. +0x178 by 0x1000ab37; conditions 0x10107dd0, actions 0x10107df0) aren't traced.
- The random numbers (0x10089e69): 127 values made by SimMain (0x10089da0) with srand(0) and the C library's rand
  (0x100de850 / 0x100de860: x = x * 0x343fd + 0x269ec3, (x >> 16) & 0x7fff: 38, 7719, 21238, 2437 ...), taken in
  turn by one cursor shared by every caller (0x1014b674, wrapping at 0x7f), modulo n. 0x10089ea9 takes from a
  second table the same way.
- The combat AI (0x100a58c0; reset by 0x100a6212: state +0x1f4 -1, last +0x1f6 -1, forced +0x1f8 -1, range +0x274
  15000 if 0, the state table +0x278 = 0x10123c48 + class x 8, 0x10123ca0 when +0x538 is 1). A state ends when its
  function says so, its end tick (+0x1fc) comes, or a state is forced; ending (0x100a7203 -> 0x100a7171) keeps it as
  the last. Gears, outside states 0, 0x10, 0x11, 0x18 .. 0x1b, are interrupted when rand(0x61) < 3: forced
  0x10123cf0[rand(0x40) >> 4] = 24, 26, 25, 27.
- Choosing (0x100a6956): a forced state (0x100a6603); gears (0x100a66b4): no target or an aircraft 0; within 1000:
  rand(0x13) == 3 gives 0x15, then with jump jets (+0x514 = 10) rand((20 - 10) x 2) == 0 gives 0x14; others
  (0x100a67f6): no target 0, an aircraft target (not being one) 2; else the table (0x100a6888): with no last state a
  random one of the first count - m rows, else a random one of the last state's row's next states. 0x100a64bd
  switches gears to 0x10123ca8's table (states 14, 16, 17, 22, 23: cover) when a cover point is within 28000
  (0x100ac564 -> 0x100279a3) - not done.
- Tables (0x12-byte rows: state, n, next[7]): gears and class 5 (0x10123998, count 13, m 8): 1 {19 1 2 3 4}, 2 {7 8 4
  19 19}, 3 {7 8 19 19}, 4 {8 7 8 19}, 19 {3 2 8 4 1 3 8}, 0 {0 1 2 3 4 4 19}, 24 {7 8}, 25 {19 2 7}, 7 {20 1 8}, 8
  {19 1 2 3 4}, 27 {19 8 7}, 10 {7 7 4}, 26 {3 1}; classes 2 / 8 (0x10123b28, 3, 2): 2 {7 13}, 7 {13 2 13}, 13 {13 2
  13}; class 4 (0x10123aa0, 6, 2): 0 {2 19 3 8}, 2 {2 19 0 3}, 3 {2 0 19}, 19 {2 0 8}, 8 {2 19 3}, 10 {19}; class 9
  (0x10123b60, 13, 7): 0 {0 1 2 3 4 4 4}, 1 {0 1 2 3 4 4}, 2 {7 8 4 4}, 3 {7 8 4 4}, 4 {5 5 8}, 19 {3 2 8 4 1 3 8}, 5
  {7 8}, 6 {6}, 7 {0 1 2 8 4}, 8 {0 1 2 3 4 4}, 9 {0 8 7}, 10 {7 7 4 4}, 11 {3}; the others (0x10123a88): 0 only.
- Starting (0x100a6a5e; the end tick 0x235a on unless set): 0 (rand(5) + 8) x 0xb5; 1 0xe24; 3 a side +-1; 4 0x1c48;
  7 a waypoint 10000 out at 0x10123860's direction 3 / 15 (4000 or more from the target) or 4 / 12, turned with the
  vehicle; 8 (rand(11) + 10) x 0xb5 backwards (+0x59); 10 0x5a8 backwards (0x2d4 when repeated, class 8 forward);
  19 0x2a6c; 20 0xe24; 21 0x389; 24 / 25 0x2d4; 26 0x43e; 27 (rand(4) + 1) x 0x5a.
- States: 0 attack (0x100a7e40, closer than min(range, 4500) forces 10); 1 (0x100a7897 / 0x100a7f95) a waypoint
  15000 from the target at 0x10123860's slot x 2 (slot by the side it is on, 0x100ab4d7), renewed every 0x21f, to
  3000 then turning to face; 2 (0x100a8135) toward the target to 5500, over within max(closing / 7.7, 1) x 8000; 3
  the same swerving 450 / 1024 of the turn, the side flipped every 0x21f; 4 (0x100a9434) with jump jets: to 5000 at
  full, a jump (+0x1e), 0x5a8; 7 (0x100a82ed) to the waypoint at 3000, over there; 8 / 10 (0x100a8294 / 0x100a8791)
  facing the target backwards at full; 19 (0x100a9a46) a waypoint 8000 from the target square to the line between
  them, either side, at 2000, again on arrival; 20 (0x100a9636) within 1000 with jump jets: backwards 0x2d4, a jump,
  0x5a8; 21 (0x100a9869) backwards at 1/4 for 0xb5 then at full (+0x56); 24 stands (0x100a7ba8); 25 turns in place
  (0x100a7bf3); 26 (0x100a7c41) stands facing, over within 5000 or off by more than 1 degree; 27 stands (0x100ac0bb).
  Every state fires through 0x10005300 at the target's bearing error (0x1000e3ff).
- The obstacle probe (0x100aa2ac: four scene rays ahead, a swerve), jumps, the torso (0x100ac0bb, 0x1000d61d /
  0x1000f705) and heat aren't done.
- +0x208 (0x100ac127's list, read by the engage test 0x100ac1e0): 0x100b05db adds a vehicle of another side that
  points at this one (+0xec), three at most.
- Jump jets: the torso record's option bit 12 (0x1003d3e9; +500 weight) gives the gear block +0x510 = 0x2d4 and
  +0x514 = 10 (0x1004e6a0 / 0x1004f86d).

## The particle engine (traced: HGSIM 0x10079c54, 0x10079dfa, 0x10079eee, 0x10078c29, 0x100790be, 0x10078e34) - src/particles.c

- Systems (0x1007953c, from a pool of scene objects made at load, 0x10079356: at most 1000) carry eight nodes
  (+0x12 + n x 0x32: an offset from the system's object, +0x30 the node's frame, +0x38 its size), an update
  (+0x336) run once a frame while the frame's ticks (0x10130770) aren't 0 (0x10079dfa, SimMain after the shots and
  the splash) and a draw (+0x33a) run as the object is drawn (polygon type 0x8000 -> 0x10079eee). +0x33e the clock at
  the spawn (0x10130768, ticks), +0x402 the type, +0x3fa the system's frame, +0x3fe (0x101316dc / the distance at
  the spawn) / 4 (0x101316dc = the player gear's +0x53c x 5 x 4: the outside view's distance).
- Types: 22 records at 0x1011e700, stride 0x1e: +0 texture slot, +4 frame count, +8 / +9 / +0xa red / green / blue,
  +0xc intensity, +0xd size, +0xe name, +0x12 lock, +0x16 order, +0x1a loop. Names: railgun, haywire, accel, laser,
  shockwave, skate, gun, smoke, grenade, mortar, missile, chunket, tracer, spark, missilespark, laserspark,
  pweaponspark, projpuff, laserpuff, pweaponpuff, missilepuff, footstep. Defaults: colours and intensity 0xff, size 8
  (1 for accel and laser). The 3D renderers read the game folder's PartSpec.ini (0x10078e34: [name] Red, Green, Blue,
  Intensity, Size, Lock, Order, Loop, Texture00..31, case-insensitive) and give each type with textures the next free
  texture slot from 0x100 (0x100790be); in software every type is untextured, colour 15, size 1. "accel" has no
  section (the file's is [ParticleAccelerator]), "railgun", "haywire" and "mortar" none either.
- Frames (the draws, e.g. 0x10083e8a): order 1 starts the system at frame 0, 2 at a random one, else -1 (a random
  frame per node every draw); every node drawn steps the system's frame on by one (so frame 0 is never shown with
  order 1); past the count loop 1 wraps, 2 holds the last, else the system ends. A Lock type's nodes keep their first
  frames (0x10079eee sets +0x10 bit 4 after the first draw).
- Sizes (the 3D renderers): base x the type's size x 0x1011e9d0[rand(24)] (1.0, one in 24 2.0), at least 1; in the
  outside view (0x1014b58c: the view 0x101316ec is 1) x +0x3fe, else x the zoom (the eyepoint's +0x18, 1);
  truncated; below 1 the type's size / 2. Each node is a screen square of that size (0x10078c29: half each way;
  corners' texture coordinates from 0x1011e998 at a random start of four), depth-sorted. In software a node is a
  pixel (the tracer, 0x100ca6c4) or a size-1 square of the node's palette colour.
- Spawns test the point first: within the eyepoint's far distance (+0x40), on the screen (0x100b87f9) and nothing
  between it and the eye (0x100229d9); else no system.
- Shells, after their move each frame (0x10019f1d; 0x100191d7 for the bouncing ones), with the frame's motion d from
  their last place: kinds 0x38 / 0x39 the tracer glow (0x10084362: type 12, nodes at (k + 2) / 8 d, drift d / 8 a
  frame, 0x17 ticks, colour 0x1f); 0x3d, 0x3e, 0x42..0x44 (and 0x45 for bouncing shells) the smoke trail when the
  weapon's +0x86 has 0x40, else the missile trail; 0x3f both; 0x40, 0x41 (and 0x46..0x48 for the others) smoke; 0x45
  the missile trail. Missile trail (0x10082556): type 10, nodes (k + 2) / 8 d off by rand(10) - 5, rand(50) - 25,
  rand(10) - 5, drift d / 8 and rand(10) up a frame, 0x6e ticks, colour 0x1f - (age / 110 x 15) / 2. Smoke
  (0x100805dc): type 8, nodes (k + 2) / 16 d off by rand(50) - 25 and wandering rand(60) - 30 a frame, drift d / 256
  and rand(10) up, 0x16a ticks, colour 0xfe - age / 362 x 15 (0xf0 at 15).
- Ground spray (0x1008514d, the 3D renderers only): a bouncing shell glancing off an object flagged 0x800; type by the
  weapon type (0xf..0x1b missilepuff, 0x25 / 0x2d pweaponpuff, 0x21..0x23 / 0x28 laserpuff, else projpuff); the system
  drifts -vx / 5, -10 (+ rand(10)), -vz / 5 a frame; nodes start within 5 and move by their own rand(40) - 20 off
  that each draw; 0x5a ticks; base size (15 - i) / 4 x 2000 / the node's depth, i = age / 90 x 3.
- Beams (0x100baf31 at the firing; 0x10018a9c keeps the beam's 16 points +0x92, mount to end in 15 steps, every
  frame while it lasts): kind 6 (accelerators) 15 segments (0x1007acf3, type 2 accel, colour 0x1f) living k x 0x16
  ticks; kind 4 (rail guns) every second point (0x1007a0a6, k x 0x16 ticks), drawing nothing (0x1007a092) and ending
  with effect 0x49 there (0x10079f7d); others (lasers) 15 segments (0x1007b956, type 3, colour 7, the beam's life,
  AFXWLLLC looped while they last). A segment's draw (0x1007a379 / 0x1007afdc): from its point to the next on the
  screen a band 5 pixels across (across x when it runs more along y, else across y; both on the diagonal, 0x10086810)
  in texture slot 0x100 + (colour >> 1), then a 1-pixel band (2 to 3) in 0x100 + colour - or both in the type's slot
  when it has textures (polygon type 0x7000: 0x1008bd80 -> 0x100012c5). So a laser is two bands of fxred_00; an
  accelerator's are slot 0x10f's (with patch 1.2's file: pweaponpuff, fxdust00) and slot 0x11f's (none: not drawn);
  in software the slots are empty and no beam is drawn.

## Shells: pools, the start, bouncing (traced: 0x100bb425, 0x100bd1e7, 0x10018975, 0x100191d7, 0x10019f1d)

- A shell needs a free entry of the shot table whose kind is its weapon's +0x10 and that has an object (gearsht1's
  HGBT pools: 40 tracers, 20 the others); else it isn't fired (no sound), its round spent all the same. Its object is
  placed at the mount and moved twice its model's radius (the mesh's +0x50) along the aim unless the weapon's +8 has
  0x40 (no weapon has); kinds 0x3e / 0x3f also get a sideways offset of rand(200) - 100 (not done).
- 0x10018975 runs 0x10019f1d for the weapons whose +0x76 is 0, 0x100191d7 for 3 (the hand grenades: types 0x1c,
  0x26, 0x27, kind 0x3d). 0x10019f1d: a struck object flagged 0x100 is a vehicle; 0x200 a structure (0x1001cc6c, the
  shell flagged 0x200); 0x400 flags the shell 0x200; any other flags it 0x400 (the ground's effect): every placed
  object as the ground. At its life's end the shell goes without an effect (0x1001b224 with 0).
- 0x100191d7 (bouncing): a vehicle struck takes the hit and ends it; an object flagged 0x800 (the ground's tiles,
  some rocks) halves x and z speed, turns y back halved, flags the shell 0x400 and sprays (0x1008514d); 0x400 flags it
  0x200; 0x200 or none turns x and z back. It moves on while above the ground. At its life's end it strikes where it
  is with its effect (0x1001b224 with 1), by the flags it gathered.

## Skeletal animation (traced: HGSIM 0x10012dc5, 0x1001386b, 0x1001325d, 0x100147b7, 0x1004e3db) - src/anim.c

- 3DI: i32 1, i32 length in frames, i32, i32 track count; tracks from +0x10: name[0x20], i32 position keys (0x10:
  i32 frame, x, y, z), i32 rotation keys (0x14: i32 frame, quaternion x, y, z, w); then the control track (i32
  count, 0x39-byte events: sound, stance, 0x10013735). Names shorter than 8 become "++++SKIP".
- A track binds to the vehicle's first object, depth first (self, child, sibling: 0x1009623a / 0x1009629f), whose
  name's characters 4..7 equal the track's (case-sensitive int compare). Objects are named by their drawn model in
  upper case (GD12RASH, W031HWRF, POF_HWRH, EYE_HDHD, DMN1TRHP: read from the running original).
- Posing (0x1001386b): each track's rotation at the frame (0x1001325d: the key on it, else between keys, 0x1005267f)
  sets the object's rotation (+0x3c, 0x10095620); TRHP's is multiplied after the object's own (0x100956b7), TRSO's,
  RASH's and HDHD's before it (0x1009566e: the twist / aim / head turn kept there). Position keys aren't read here.
  Gears and infantry are then stood on their lower sole (root y = vehicle +0x78 - lowest sole).
- Sets (+0x5ff): 0 at first; version 2 gears (0x1004e6a0 -> 0x1004f1a6) each weapon of kinds 8..16 in slot order:
  0x1004e3db (types 2..8, 0xd, 0xe, 0x21..0x25, 0x28: 0x100 rifle; 0x1d..0x20: 0x200 bazooka; else unchanged).
  Version 1 (0x1004f86d -> 0x1005054d): "infa" in the GDF block's name (infantry): type 0 0x100, 0x29 0x200; else
  0x1004e3db. Animation id = set + state, + 0x1000 for class 9 (0x1003f7b0), + 0x5000 / 0x4000 for the V13 / V63
  aircraft; names 0x100147b7 (GNW/GRF/GBZ/DNW/DRF/DBZ + STAND, STEPL, ..., V13SPINN ...). State 0 = stand.
- Checked: the Hunter in GRFSTAND, mission 1 under Wine, every right-arm object's place from its root within 0.1
  (RAUP 128.6 111.1 -10.6 ... the rifle's POF_HWRH 125.7 98.3 344.4); tests/test_data.c checks it.

## The cockpit eye (traced: 0x100c4b81 / 0x100c4c26, 0x100373fc)

- The vehicle's +0x48 is the EYE_ object (the root if none); gear +0x524 = that object's local y less the root's
  world y at load (0), the Hunter's 15.73 (EYE_HDHD's link from GD11HDHD). The camera (0x100373fc) is the eye
  object's world transform of (0, +0x524, 0): eye 155.6 + 15.73 = 171.3 above the root for the Hunter, as measured.

## HUD: the nav label near the target (0x10054ae9, 0x100acc00, 0x10021519)

- The windows draw (their +0x13c) before the nav marker (0x100538b0 -> 0x10054ae9). Window 12's draw stores the
  target's projection (in view or not) in 0x1014cab0 / 4 whenever it has a target; without one they keep the last
  (0 at first). The nav's label goes to window 20 when abs(ftol(nav x - 0x1014cab0)) <= 30 and the same for y.

## The sound name registry (0x10007abc, 0x10016080, 0x10016aa0)

- Ids from 1, a name's the first time it is used (every sound play wrapper and the radio queue register), never freed
  (no use counts down); reset at the sound's start (0x10015950 -> 0x10007a70). In the running mission 1 after 40 s:
  AFXHGWKL 1, AFXHGENG 2, AvoM011S 3, (an empty name) 4, AFXLMG_F 5, AFXWISTB 6, AFXWIBUG 7, AFXBLDED 8, AFXEXPFI 9.
- 0x10016080: the table 0x107f9780 (8 bytes by id: priority, limit, +4) all -1 but 0x2c entries from 0x10108d08
  (id, priority, limit, +4): e.g. id 1 80 -1, 11 80 1, 154 -1 -1, 201 10 1, 148 100 4. The radio queue (0x10016aa0,
  every caller's priority -1: the table's) places a message before the first waiting one of lower priority; a pair
  matching a waiting one is dropped when the limit is -1, else once that many match.

## The AI's modes and rules (traced: HGSIM 0x1000a811 .. 0x10010412) - src/units.c, src/ai_rules.h

- There are no AI files: the behaviour is the rule sets compiled into HGSIM. 0x1000ed62 fills the table 0x10834e80
  (entry 0 none) with the 12 sets at 0x101072d8 (tools/ref/gen_ai_rules.py dumps them to src/ai_rules.h). A set:
  i16 count, a pointer to (i16 mode, i16 rule count) pairs, a pointer to the rules, 12 bytes each: i16 condition,
  i16 a1, i16 a2, u8 action, i16 the mode to set, i16 its argument.
- A vehicle (record `+0x16c` active rules, `+0x170` / `+0x174` / `+0x178` three slots) gets set 1 in slot 0 at load
  (0x1000a223 -> 0x1000fc1a(v, 0, 0, leader)) and the objective's set in slot 2 (0x1000f7d8 / 0x10010412:
  0x1000fc1a(v, 2, lowest bit of the objective type + 1, leader)). 0x1000fc1a picks from the class's selector
  (classes 1 / 9 0x10107c10, 2 0x10107cd0, 3 0x10107c50, 4 / 10 0x10107d10, 5 / 8 0x10107d50, 6 0x10107c90; 16 i16
  pairs, the first for the group's leader). Every selector reads: 0 -> set 1; type bits 1, 2 -> 8 / 3; 4 -> 7 / 2;
  8, 0x20, 0x100 -> 10 / 5 (aircraft 12 / 5 for 0x100); 0x2000 -> 9 / 4; 0x4000 -> 11 / 6; others 1.
- 0x1000ab37 builds the mode's list: slot 2's, 1's, 0's rules for the current mode (+0x1a2), each (condition, a1)
  once. 0x1000e750: a mode none of the slots' sets list can't be set.
- 0x1000a811, each tick (guarded by the sim clock 0x10130768 at `+0x198`), for a vehicle the sim drives (+0x14 2) out
  of mode 0xc: the group's leader runs 0x10010412; then 0x1000a988: 0x1000adb8 (fighting back), then the rules in
  order. Arguments through 0x1000d171 (0x40 the target +0x1a6, 0x2a the point +0x1a4, 0x25 the code the condition
  found). Conditions (0x10107dd0): 1 0x1000c427 the nearest target not destroyed and seen within a2 x 100 (-3
  any); 2 0x1000c502 the farthest beyond a2 (-3 0, -4 +0x1ce, -2 +0x1ca, 0 its radius); 3 0x1000c1ee within its
  radius (a2 0; in mode 7 a reached waypoint moves on to the next and gives 0) else as 1; 4 a1; 5 never; 6
  0x1000cace the target destroyed (a player's-group vehicle speaks reply 4); 7 0x1000c9d8 (unless +0x1aa & 3) the
  nearest seen within a2 (-2 +0x1ca, -1 +0x1c6) by 0x1000c764. Actions (0x10107df0): 0 go on; 1 clear the stack; 2
  push (mode, target) into the stack's one place (0x1000cfcc); 3 pop it and set that mode, going on to the next rule
  (going on with the rule only when nothing was pushed); 4 0x1000eda7: the leader's +0x19c / +0x19e = (condition,
  code), not taken. A taken rule sets its mode (0x1000e7c9) and ends the tick's AI; no rule taken runs the mode's
  function (0x10107d90: 0 / 0xc 0x1000cb29, 3 0x1000cf4d, others 0x1000cb8f).
- 0x1000e7c9 (mode, arg, push): push 0 clears the stack, else 0x1000cfcc; 0x1000d70f ends the old mode; mode 5 on
  0x2201 (the leader) asked of the leader is mode 0; 0x1000bc02 resolves special codes (& 0xf000) to the nearest seen
  (0x1000c764 with -3); +0x1a4 = +0x1a6 = it; 0x1000d9de starts the new mode (2: the fire decision `+0x1ba` = now +
  rand x 0x16; 3: throttle 0; 4 / 0xb: +0x1aa = 1; 5: the formation slot as a waypoint, 0x1000ebfc / 0x100428c2; 7:
  four waypoints about the target, 0x1000e963 - a vehicle's both standing heights + 3000, at least +0x1ce, a
  structure +0x1ce, a nav its radius; 0xd: the flank point; 10 / 0xb: +0x18 | 0x10 and the engine state +0x4f0 | 3,
  powered down, the flag starting the engine again when the mode is left); then 0x1000ab37. 0x1000e6f5 sets a mode
  only when nothing is pushed.
- Codes (0x1000e1a8): 0x200 | vehicle, 0x100 | nav (waypoints 0x100af430 are navs of radius 3000), 0x400 |
  structure; 0x2100 the group's reach (0x20) objective's nav (0x10069aac), 0x2101 the vehicle's waypoint +0x1d2,
  0x2200 the player, 0x2201 the group's leader, 0x2202 itself, 0x4200 the player's group's vehicles, 0x4201 every
  hostile vehicle (0x10042b80 and not side 2). Radii (0x1000d1f1): a nav's, a vehicle 100, a structure 10000, at
  least 100. Seeing (0x1000d1ca -> 0x100b05db -> 0x100afe82 / 0x100afc5b / 0x100b0379): the sim's vehicles see any
  standing target (the sensor limits are the player's alone), its distance at +0xd0; a vehicle or structure within
  its height + 20000 is marked reached by the seer's group (+0x18 | 0x20, +0x1a | group bit); navs by the player only.
  Done (0x1000e495, by objective type): 1 / 2 / 4 / 0x1000 destroyed (a nav never), 8 / 0x100 reached by the group.
- 0x1000adb8: unless +0x1aa & 1, a hostile vehicle on this one in mode 3 (0x1000d0ba) that it isn't on: mode 2 on
  it, pushed, and the same for its group's members (not the player) not in 2 / 3 on it.
- The group (0x1000f7d8, at the start 0x1000a100 and whenever the group's current objective changes, 0x1006932f):
  each member the sim drives takes the objective's set in slot 2; the wait 0x400 puts it in mode 10, 0x800 / 0x10 in
  11, others in 5 on the leader (the leader in 0), +0x1aa = 0x40 | 0x1000fbf9(the objective's +0x31: 1 -> 2, 2 ->
  1); a group the player leads does that only the first time (0x1012d4f8). The objective's +0x30 is its count
  (runtime +0x79, 0x10066090).
- 0x10010412 (the leader, each tick): its pending request first (0x1000ff32: 0 -> 0x1000f7d8 again, 7 -> 0x1000ff96:
  on a defend objective every armed member with +0x1ae not in 2 / 3, else the first such member with +0x1aa & 3
  clear and not the leader (by +0x1a8, always 0), else the leader: mode 2 on the code, pushed, +0x1aa | 0x20 &
  ~0x40); then for a group the sim leads, an objective (not 0, not & 0xe10): the first target not done whose
  members on it (by type and mode: 4 in 7; 1, 2, 0x4000 in 2 / 3; 8 in 2; 0x20 / 0x100 / 0x200 / 0x400 in 8; 0x2000
  in 4; 0x1000 any) are fewer than the count (0: the group's size) goes to the first member in mode 0 or (armed) 5
  that isn't the leader, else the leader in mode 0: slot 2's set, the mode by type (4 -> 7; 1 / 2 / 8 / 0x4000 ->
  2; 0x20 / 0x100 / 0x200 / 0x400 -> 8; 0x2000 -> 4; 0x1000 -> 0) on the target, +0x1aa | the flag.
- The modes' functions (0x1000cb8f): 2 0x1000d2bd / 0x1000d679 toward the target within its radius and the fire
  controller (0x10005300); 4 drives away (+0xe4 + 180), at 1/128 for a gear; 5 / 6 / 7 / 8 0x10010aa3 (a gear's
  torso weave, +4 of the control +-5 every 0x20 / 0x40 ticks) then toward the point; 5 the formation waypoint again
  after; 0xd / 0xe toward the point; 0xf the cover point (0x10027732 / 0x100abd9d); 3 0x1000cf4d the combat state
  machine; 0 / 0xc 0x1000cb29 (throttle 0, aircraft circling 0x10010e31 / 0x10010d9c); others the throttle 0.0125.
- Set 1's rules (all vehicles): mode 0 / 5 / 10: an enemy within +0x1ca (+0x1c6 in 10) asks the leader; 2: the
  target within 35000 -> 3 on it; destroyed -> pop or 5 on the leader; the waypoint beyond +0x1ce -> pop or 8; 3:
  as 2, beyond 35000 -> 2; 4: the target beyond 50000 -> 0; 7: an enemy within +0x1ca -> push, 2 on it; the point
  reached -> 8 on the target; 8: the target reached -> 5 on the leader; 0xd: the point reached -> 3 on the target;
  0xe: the target reached -> 0 on the nearest enemy; 0xf: the point within 1000 -> 0 on the nearest enemy.
- GPS `+0xa` / `+0xc` / `+0xe` (u16, vehicle +0x186 / +0x188 / +0x18a): 0 read as 250, x 100: +0x1ce (the leash),
  +0x1c6, +0x1ca. Mission 1: 500 / 400 / 400.

## The AI's weapon choice (traced: 0x100073b7, 0x100060a7, 0x10006473)

- At each fire decision (0x10005a87 / 0x10005570) 0x100073b7 asks whether to choose again: the selected weapon out
  of its band (0x1000502f: 3 nearer than +0x4c, 2 within the reach, 1 at it, 0 beyond), the target's kind
  (0x10006b27: class 9) not the weapon's (0x10006cb4: types 0, 1, 9, 0xc for infantry), empty, or another weapon of
  more power (+0x78) in its band (0x10007313).
- 0x100060a7 (+0x1be 0): over the slots from the next (0x100bbcef: +8 & 4 weapons), each 0x10005ef1 passes (ready,
  loaded, band 1 / 2): +1 the first, else +2 endless or more ammunition than the best's; +1 when +0x86 & 0x40 matches
  the aim being blocked (0x10006af8); +1 when its infantry kind is the target's; power: +1 the first, +3 more than
  the best's (not infantry), +5 less (infantry); +2 guided; a non-artillery weapon (0x10006d13: kinds 0x3d, 0x42,
  0x43) +2 with artillery selected, +1 an aircraft target (0x10066eeb), +4 a structure (+0xec & 0x400). The best,
  ties to the later, is selected; types 0x16 / 0x14 / 0x10 raise the control's +0 (their pitch).
- 0x10006473 (+0x1be set): every weapon in its band, loaded and working is armed (+0xc) while the heat stays under
  +0x1e0; the first guided ready one is selected (else 0x100bc0e4's fire group).

## B20 and the situation markers (traced: HGSHELL FUN_10149529, FUN_10017c1d, FUN_100e97ee, FUN_10034d31)

- B20: actions 6 / 7 (event 0x21) run FUN_10017c1d on the game list and the accept / delete buttons: with no selection
  (FUN_10002110 = -1) the button's +0x48 disables it, otherwise +0x4c enables it.
- Situation markers: each marker's SHP icon is drawn by FUN_1003167f -> 0x1017f858 at the point plus frame 0's x0 /
  y0 (the hot spot at the point). The label's rect (FUN_10034d31, SHP case 0x10183ddb) uses frame 0's first dword:
  x0 = x + 1 + (dword >> 16), right = x + (dword >> 16) + 2 + text width, bottom = y + (dword & 0xffff), top = bottom -
  font height. The dword is the frame's canvas (width - 1, height - 1), not its drawn box.

## The AI's cover states (traced: HGSIM 0x100a64bd, table 0x10123ca8, 0x100a8aa4, 0x100a8c28, 0x100a8dd6, 0x100a8f84, 0x100a9095, 0x100a9020, 0x100a6a5e / 0x100a7203's cover cases) - src/units.c

- The table (0x100a64bd, at each choice): a gear (class 1, not dying: +0xbdb != 5) takes the cover table 0x10123ca8
  while a free cover point lies within 28000 of it (0x100ac564 -> 0x100279a3: the points not taken, +0x10, nearer than
  the range, nearest first), else its class's (0x10123c48 + class x 8). Switching to the cover table forgets the
  current and the last state (+0x1f4 / +0x1f6 = -1); switching to the class's with no last state starts by the target
  (+0x1a6): 0 not a vehicle, 2 an aircraft (0x10066eeb), else 1. The cover table: 10 rows, the first pick rand(1)
  (state 14): 14 -> 17 16 16 17 17 16 16; 19 -> 14; 25 -> 19 22 14 23; 26 -> 19 23 22 14; 27 -> 19 14 23 22; 23 -> 16
  22 14 23 17 23; 22 -> 17 22 14 16 17; 16 -> 22 23 23; 17 -> 22 23 22; 10 -> 14.
- The state's words: +0x200 a timer, +0x214 its step, +0x218 a radius / shot count, +0x21c / +0x220 / +0x224 the walk's and
  the peek's timers, +0x228 the outcome (1 got there, -1 failed), +0x22a the point reached, +0x236 the point in use.
- 14 (0x100a8aa4; no end time): step 1 picks a point against the target within 28000 (0x100ab7f6; no points at all:
  failed), step 2 walks there (0x100abd9d: 1 there -> 3, 2 the point another's -> 1), step 3 succeeded. It aims all
  the while (0x1000d1ca, 0x1000e3ff, 0x10005300).
- 22 / 23 (0x100a8c28 / 0x100a8dd6; the radius starts at 10000): step 1 widens the radius by 10000 and takes, of the
  free points within it, the nearest to the target (22, 0x100aba26) or the farthest (23, 0x100abae4) (0x100abba2 ->
  0x100ab93f; none: the nearest free point of all, 0x10027865); step 2 walks there (there: 3, else back to 1); 3
  succeeded (+0x22a = +0x236).
- 16 (0x100a8f84; 0x712 ticks; it takes the point at its start, 0x1002708f: +0x10 = 1, +0x14 = the vehicle):
  crouched (0x100ac059: throttle 0, +0x54 = 1), turned to the target beyond 10 degrees (0x1000d679; 0x100a7b49 gives
  a still vehicle 1/640 throttle to turn); over by 0x100a9020: a shot of another side within 50000 coming its way
  (0x100abf2d: velocity . (vehicle - shot) > 0) forces 22 with the outcome 1, the vehicle engaged (0x100ac524) forces
  23 with -1.
- 17 (0x100a9095; 0x3fa2 ticks, the first hide after 0x5a8; takes the point): engaged (0x100ac524) - stand, face the
  target, failed. Else step 0x11 (peek): standing, it turns to the target and, the aim ray blocked and within 10
  degrees, straffes (0x100ac5dd: the control's +0x57 / +0x58, a side by rand(2), 0x16a ticks; the time out counts as
  seen); seen: 0x21, firing, each shot counted (0x10005300's result); after 8 shots or its time: step 0x12 (hide,
  0x43e ticks): back to the point (0x100abd9d), then crouched; its time out: peek again for 0x5a8.
- The end (0x100a7203): 16 / 17 give the point up (0x100270bf) and stand (0x100ac08a); 17 stops its straffe
  (0x100ac0bb(2)); an outcome -1 (or a forced end) forgets the state, the last state and the points.
- 0x100ac524 (the vehicle engaged): the player of another side within 15000 whose view ray (0x1000510e: heading +
  twist, its pitch) strikes this vehicle first, or strikes nothing while the player targets it; else (0x100ac1e0)
  a vehicle of its +0x208 list (another side, its target this one) within 15000 whose aim ray finds it (0x10004d60).
- Combat state 3 (0x100a58c0 case 3): the obstacle probe (0x100aa2ac) runs after the closing in; only when it doesn't
  steer is the swerve (+0x85 x 450 on the control's turn +0xc) added.

## Objects' kind (0x100c058b -> 0x100224c0, 0x10022876, 0x100aa8f3)

- A scene object's +0x34 is its OBJ record's +0xc (the port's OBJ +4), 4 outside 0 .. 8, and 8 for the names starting
  "tl1m" / "TL1M" (the ground tiles, 0x101245a8 / 0x101245b0). The kinds' handlers are 0x1010e508 (3 per kind; the first,
  the walk handler, exists for kinds 0, 5, 8). The obstacle probe passes a struck object (0x100aa8f3) when its kind has a
  walk handler and the struck polygon's |normal y| >= 0.766, or its flags (+2) & 0xf0 are 0x50.

## The torso's tilt (0x10005a87 / 0x10005570 -> 0x1000d64b -> 0x1000f705; 0x1005d75c's dum_trso turn)

- The fire controllers set the control's +0 = -(x x 3840), x = the pitch to the aim point (+0xe8) / 3840 stepped by the
  decision roll (k x 2 / 65536 toward its sign), held to +-1/64: about -pitch, +-60 degrees. Mode 3's end (0x1000d70f)
  zeroes +0 and +0xc.
- The dum_trso object (+0x48c) is turned each move (0x1009556a order 1: Z(0) Y(a2) X(a1)): gears and infantry a1 = the
  tilt (+0x1c) / 3 / 2, a2 = the twist (+0xc) / 1.5; classes 4 / 10 a2 = the twist only; the others a1 / a2 / a3 =
  +0x6c / +0x70 / +0x74 (+0x6c the tilt x 0.5 only with +0x560 bit 0x2000).

## The aim distance (traced: 0x1001fa46, 0x100bcd98, 0x10039b80 / 0x10039bd2, 0x100bcf44, 0x100bcec7)

- The vehicle record's +0xa8 is a lag (0x10039b80: +0xa8 the clock, +0xac the target, +0xb0 the value, +0xb4 T =
  ftol(0.2 x 181) = 36), started at 50000 (0x1001fa46). Each move (0x1005d75c -> 0x100bcd98): the 150000 ray from the eye
  object (+0x48) along the aim (0x100bcf44) striking first an object flagged 0x100 (a vehicle) or 0x200 (a structure)
  sets +0xc0 to its distance (2000 if within 2000); +0xac = +0xc0 (0 at the start); 0x10039bd2 steps it (integers:
  (target - value) x ticks / T, stopping at the target). The reticle (0x10055de4) and the shots aim that far along
  the ray (0x100bcec7).

## Animations off the screen (0x10013d53, 0x10013cd8)

- A vehicle other than the player's isn't stepped when its sphere (radius = the focal length (0x1011f9e8 + 0x94) x its
  standing height (+0x53c) / its depth) lies more than 25 pixels off the view's rectangle or its depth less the radius
  is past the far distance - unless its playing or wanted animation is one of 4 .. 8, 0xd, 0x11, 0x15, 0x17 .. 0x19
  (0x10013cd8).

## Movement contacts and weapon handling

- 0x1005d75c calls 0x10056c90 for the player or vehicles in state 2 or 4. It tests vehicles (0x100571d7) before
  scenery (0x10057e1e / 0x10022f92). The port sweeps against the other vehicle's +0x53c radius and removes inward
  velocity at vehicle contact. For kinds 0 and 1 the movement callback tests the world-space box of the posed
  vertices (0x10023199 -> 0x10021d83 -> 0x10024135). A scenery contact reflects the direction about the hit normal
  and quarters the speed and residual travel (0x10057060). The remaining original branches handle movable objects
  and vehicle classes.
- 0x1005815c / 0x100589ad handle impact reactions. Above 1/3 unit per tick they use bands of relative vehicle speed
  (own speed against scenery) times six, at 31, 51, 71 and 101. The port uses the original damage bands, collision
  knockdown chances and the collision damage option at hgdif.cfg +3. It counts a continuous contact once.
- A ready hand grenade (weapon kind 0x3d, slot +0x20 != -2) sets gear +0x562 bit 0x800 instead of starting a burst
  (0x100bc53d / 0x100bc69b / 0x100ba550). The animation's stance=1 event (0x10013b90) signals the slot at 0x100baa53.
  The slot begins counting its 45-tick interval at 0x100bab8e. Verified with stock Hunter walking and running clips.
- Shell shots at 0x100bb4de add recoil for the local player at half throttle or above with the wheels up. The weapon's
  unsigned +0x74 plus the slot's +0x24 less the gear's +0xbd7 handling gives 5, 15, 20, 25 or 45 degrees for a deficit
  of 1, 2, 3, 4 or more. Ammunition classes 0..3 give slot modifiers 0, 1, 1 and -1 (0x1004f122 / 0x100504a6).
  The control step (0x10061b10) subtracts the accumulated kick from the tilt lag's target, clamped at -46 degrees
  for that step, then clears the accumulator. The arm-actuator and unprotected hydraulics crits each reduce positive
  handling by one (0x1005bc7b / 0x1005bdac).

## Player pose and movement effects

- The torso pan and tilt keyboard axis limits are 90 and 60 degrees (0x101140a8 / 0x10114028). The skeletal pose
  applies twist / 1.5 and tilt / 6 to TRSO, uses the aim point for RASH's pitch and applies half the tilt and twist
  at the head. The camera uses the eye matrix and one tenth of its roll. The firing direction includes one quarter
  of the twist and full tilt. A Hunter capture of the standing and aiming eyepoints is checked by test_data.
- Crouch stays active while either crouch or pickup is held. Releasing both clears bit 0x10 (0x1005f98c).
  The standing height remains 245.273 units for the stock Hunter during crouch. The original’s Stand control
  also gets the gear back up after a fall.
- Footplant dust uses type 21 (0x10086007 / 0x10085992) at the lower posed sole (0x100408a3), with eight nodes and
  181 ticks of life. Leg loss starts the 3620-tick emitter timer at +0xc39 (0x1005d995). Type 7 smoke rises at 400
  from the left sole while down, or at 5 from root y + 150 otherwise (0x1005d9cc). The port uses the archived PartSpec
  texture sequences, a 543-tick puff life, and excludes the emitting gear's own hitbox from its visibility test.
- Infantry damage branches around ordinary part destruction at 0x1005aa88 and plays one of AFXINFD1 through
  AFXINFD3. The class 9 death clip is state 0x18 plus the animation set and 0x1000 (0x1003f7b0). The port plays it
  through and holds the final pose with the meshes intact. The vehicle contact path (0x10058796 / 0x10058f0d)
  can kill infantry on impact when damage is enabled.
- The jets' flames: 0x10060491 (the control), with jumps left (+0x510 > 0) and a burn running (+0x518), calls
  0x1005359c each step: effect 0x19 (0x1001b372) at the vehicle's mount objects in slots 4 and 5 (+0x4a8 / +0x4ac: the
  0x126 + k table the builders fill with the weapon zones' POF objects in record order, 0x1004e6a0 / 0x1004f86d). The
  1.2 effects table lacks kind 0x19, and stock jet-equipped Mamba GQGMAMB1 has four mount slots.

## Waypoints, contacts and vision

- Autopilot uses head option bit 4. An original Hunter replay selected Echo and steered at rest while leaving the
  throttle at zero. The 5 key set throttle to `4/9 / 64`, and Right immediately turned autopilot off. The port
  uses the AI's steering and obstacle probe, advances to the next visible unvisited waypoint and stops after the last.
- Target indices in MTBL actions use all eight bits. Mission 8 gives Draco 40 city targets including structure 79.
  The shot and explosion paths record the last attacker group for the objective test at 0x100684db. The test
  consumes a matching hit. Reticle scanning (0x100b0bd8) opens target selection to objects missing from the radar list.
- The infrared change at 0x100306a3 blends toward the mission's PALG slot 12 across 181 ticks (0x100b9670).
  In Direct3D, the view colour switches from white to (75, 255, 75). The textured and animated polygon callbacks
  use that colour at 0x100012c5 and 0x10001513, and the palette callback multiplies it into RGB at 0x1008bf40.
  Effects drawn through those callbacks inherit the tint. The fog colour is set separately from the material.
- Enhanced vision uses the outline path at 0x10026788. Mission terrain draws dark red and vehicle parts draw blue
  in the reference scene. The port uses these colours for solid shaded low-light surfaces so terrain and scenery
  occlude contacts.
- Vehicle shadows are registered at 0x10096fca and follow the ground height plus 10 (0x10096db1).
  The polygon callback at 0x100987ad projects model polygons straight down. Infantry and distant gears use
  the square path at 0x100983f6. Software draws black and Direct3D uses black with alpha 128 for model shadows.
  The port depth-tests them against the rendered scene and clips translucent shadows to the terrain triangles
  they fall on. All faces on a receiving triangle share the same inverse depth, so overlapping faces shade it once.
- The Auto Target Missile ability marks the last visible enemy projectile of kind 0x3e or 0x3f with the HMISLTGT
  shape. The native HUD reproduced the mark in the same viewport and cleared it for friendly projectiles or an
  untrained pilot. Intercepting projectiles is a separate simulation path.

## Tour of Duty faction points and front line

- The Tour debrief at 0x100dfc31 copies the eight faction counters and 19 front-line coordinates into the input
  for 0x1010f690. The routine awards victory, intel, supply and reinforcements by mission type and faction.
  The winning faction advances the selected area's front line by 0.01 and receives 10 base reinforcements.
  The other faction receives five. The active mission uses the updated campaign values when generating its successor.
- HGSIM 0x1005a1ef counts the player's kills by the defeated vehicle's faction and armor class. Version 1 vehicles
  take that class from equipment kind 1 (0x1004fba8). Class 4 vehicles use bucket 6. The debrief combines buckets 2
  and 3 and takes the low byte of each sum. Casualties cost intel and reinforcements and add to the other side's
  victory score.
- The port assigns one winning faction from the mission outcome. A South victory in the original set bit 3 and
  saved points `0 0 0 5 / 3 4 0 10` for a type 2 mission with zero casualties. A live South abort set the North
  win bit and saved `3 0 0 10 / 0 0 0 5`. Executing the original x86 routine for 480 inputs reproduced the same
  totals and front coordinates as the port.
- The debrief's transfer action at 0x100eeb51 uses base combat priority, the win streak, mission-type counters
  and the five packed six-bit kill counts. It adds the newly available units to stat 8. The Barracks selects the
  active unit in stat 7. The port also evaluates existing saves when they enter the Barracks so previously earned
  offers are available there.

## Weapon groups and self-destruct

- The English `INPUTW.MAP` assigns Shift+1 through Shift+3 to group membership for the selected weapon
  (0x100bc3c0). Semicolon arms the selected group. Num Lock, Keypad Divide and Keypad Multiply select groups 1
  through 3 with 0x100bc0e4 and arm the group once per pull. Backslash toggles group fire for Space, using the original
  group-fire voice. 0x100bc53d arms groupable slots with weapon flag 4 and restores the selected slot afterward.
- `SELF_DESTRUCT` (Ctrl+Alt+X) sets control byte 0x4c at 0x1003c777. The handler at 0x1006061b switches a running
  gear to state 7 and sets a deadline 362 ticks ahead. At 0x10061db5 the game destroys it after that deadline and
  opens the tracking camera for state 4. The port keeps the countdown on the mission clock so pausing freezes it.

## The target display (F9; traced: HGSIM 0x100ad8cb, 0x10053140, 0x10026610 mode 4)

The following notes describe the retail draw path. From v1.4.10 the port uses `world_draw_wireframe` for F9,
with damage colours from the scaled zone totals. The 60-tick bracket animation, the sidestep speed and
the muzzle flash falloff are port choices. The weapon effect table supplies the flash lifetime.

- GAMEKEY.MAP TOGGLE_TARGET_DISPLAY F9 -> command 0x12: 0x10123d60 ^= 1, AFXHDWPS (priority 7) when the player's
  vehicle record's +0x18 has 0x2000.
- It is window 11's draw (0x107f22cc: +0x13c = 0x100ad8cb, +0x144 = 0x100adc95 clear, +0x138 0x100adccd, mode +0x30 =
  8 from 0x11c; 0x100654a8 steps +0x30 through 14 modes - the MFD cycling, no default key). Window 11's table entry is
  (25, 145) - (52, 35) in every set (x1 < x0, y1 < y0: no area). With 0x10123d60 on, each frame while the gear runs
  (0x107f2398, the vehicle's state, == 2):
  - a nav target (0x100): VTGT_NP / VTGT_NR (0x20: visited) through 0x100568a8 at a quarter of window 11's size in its
    rect - clipped away by that rect;
  - a vehicle (0x200) or a standing structure (0x400, its +0 & 4 clear): the camera block (0x1011f9f0, 0x68 bytes) is
    saved; 0x1011fa24 = 4 (the polygon colour mode), 0x1011f9f4 = 0, 0x1011fa2c = 0, 0x1011fa28 = 0, 0x1011fa0c /
    0x1011fa10 = 0; 0x10053140(0, the main view's own viewport +0x18, a copy of the main view, the target's object
    (vehicle +0x44, or the GT object 0x1009e936), 0) draws that object alone (0x100915e7) with the main view's
    camera and flushes it (0x100020d8) over the frame; the block is restored. 0x100ad8cb's other locals (the player's
    +0xd8.. and a distance from the target's size, 0x10103730 x +0x53c) are computed and never read.
  - 0x10026610 in mode 4 gives each polygon one colour by its object's +2 flags: 0x200 -> 0x17; 0x400 -> 7; 0x100
    (a vehicle's part) by its object's brightness nibble (+0 & 0xf0): 0 -> 0x10, under 8 -> 0x1f, else 4 (with
    0x10148df0 set only 21 % of the time, else 0x10), as 0x2000 | colour; any other -> 1.
  - Window type +6 == 1 flickers the display (30 % to blank, 70 % back; 0x1014cac0), above 2 blanks it: +6 is set
    only through 0x10021a02 (window +0x12c), which nothing calls.

## HUD layout and cockpit controls

- HGSIM 1.2 writes 40 bytes to `mercs.hud` at 0x10065220. The seven little-endian mode values belong to
  windows 2, 11, 18, 22, 27, 28 and 29. The weapon display flag, compass flag and radar mode follow.
  0x10065304 loads the file. F11 applies the saved layout at 0x1006539d and resets the default layout at
  0x100654cf. The reset mode row is 1, 8, 9, 10, 0, 12, 13.
- Tested the seven dispatches and all 14 modes on windows 2 and 18 with assigned commands in a scratch
  retail installation. Window 2 has no active draw callback on the stock cockpit. Window 11 retains its
  dedicated target outline draw. Window 18 uses 0x10065779. Modes 3, 4, 5 and 7 request the rear, forward,
  down and ordnance cameras. Mode 6 draws the inset radar when permitted by difficulty byte 9, and mode 9
  draws the throttle and speed. The secondary forward viewport at 640 × 480 is 103 × 81 pixels from (517, 229).
- The Cockpit Controls builders use B65 for the category, device and action columns and B66 for the modifier
  and input lists. The port adds direct key capture, alternate bindings and named profiles. The mission
  dispatcher uses the same map for key presses and held input. Controller actions use the normal default
  operations independently of the keyboard bindings.

## Narrated briefing scenes

- 0x100725fb loads the objective record at the current narration index. 0x10110644 strips its suffix and
  loads type BRF, including the references ending in `.txt`. 0x101106dd reads six camera floats, a prop count,
  then 49 bytes per prop. Each prop holds a 13-byte WTB filename, position, Euler angles and axis scales.
- The prop group rotates about the midpoint of the loaded prop origins (0x100729a4). The briefing viewport
  draws the alternate map background under the scene and restores the operational map at the end. Stock
  missions reference 38 available 3D scenes and two assets absent from the archive.
- At 0x10071ce2, arrow keys change camera pitch and heading by five degrees per event. The numeric keypad moves
  the camera 100 units per event along the world axes. The next objective's scene reloads its initial camera.

## LAN lobby setup

- B49 supplies the total mission count, initially 1 with bounds 1–10 (0x1015db16). The shell stores it in the session
  at +0x1051 (0x100d2bfa / 0x10122b6e). B39 Continue consults the remaining count (0x10152e44 / 0x100d33a6 /
  0x100d3461 / 0x10122aec) to reopen B46 or B47 for another mission or return to B36. The port retains peer IDs and
  includes the mission number in series traffic so late datagrams from an earlier mission cannot change the new one.
- The host now shares the mission preview's seed and type before launch. The same generation choices fill
  the briefing without writing scenario assets or advancing Tour history. The host and guests stage the
  required records before replacing the generated assets. The scenario file is published last.
- B46 and B47 select stock gear by the existing GDF catalog. The launch message carries player IDs and
  catalog indices in the finalized roster order. The guest checks those IDs against its round roster before
  building the mission. Older port clients participate using the mission's default gear.
- The retail briefing puts pilots of the same faction on the same team. Two Southern players saw the computer as
  their opponent and shared one replacement counter. A Northern guest and Southern host started at different navs
  and used separate counters. Free For All lists everybody under allies in briefing and gives each pilot a separate
  in-mission group. The port negotiates the faction data before launch and uses it for teams, scores and replacements.
  The two-player retail co-op Search and Destroy round loaded a 'C' template with USERSTAR and COMPUT01 rather than
  EN00STAR and EN01STAR. The two pilots went into group 0 and two computer Gears from COMPUT01 went into group 1.
  The port generates the 'C' template for co-op, binds all pilots to USERSTAR in memory and runs the scenario's AI objectives.
- In multiplayer, 0x10039602 selects High and clears invulnerability after loading hgnet.cfg. The vehicle
  initialization at 0x1004e608 doubles each network vehicle's internal points, including mission AI vehicles.
- DISPLAY_OBJECTIVES (0x1003c5d4) cycles window 13 from hidden to objectives to scores in multiplayer. At 0x100b25c1
  the score list starts one font row below the window's text origin and formats the participant name followed by the
  signed score (0x107caa60). Window 25 shows the local kill count when window 13 is hidden (0x100b3099). Both
  local player names and the kill counter match the retail Software font pixels at 640×480. The original
  skips flags 0x4800 and reads every remaining vehicle's name at +0x120. The original team mission showed
  two rows named Gear after the two pilots. 0x10035105 scores a kill against another group as +1 and a kill
  within the same group as -1. In current port sessions, each vehicle's simulation owner sends the cumulative
  KI column by vehicle index, including the host's computer-controlled vehicles.
- After a LAN player's destruction, 0x1003ae35 sets a delay of 0x43e ticks. Space regenerates the Gear while the
  shared team counter at vehicle +0x164 is positive (0x1003b1f8). Retail Search and Destroy began with four on each
  side, and both allies saw the same counter decrease. Free For All leaves the counter at 0xff and does not spend
  replacements. 0x1008a560 tests formation slots for occupancy before placing the replacement. The native host
  uses those slots and checks scenery and vehicles. A port life number keeps old damage and weapon updates from
  being applied to a replacement. The spectator path (0x1003b33f / 0x10037339) advances through the roster and skips
  hidden or disconnected vehicles. Window 16 draws the prompt over the exterior view.
- The objective end check (0x1006932f) distinguishes a group winning from all groups being decided. The network
  end check at 0x10032570 also ends the round once all vehicles are out. A surviving team still has its outstanding
  objectives to complete.

## Radio texts with the voices off (traced: 0x10016aa0, 0x10016f28, 0x100177d4, 0x1009a... language lookups)

- A voice record (0x18 bytes: the name, +0x10 the text, +0x14 the .sfl) gets its text pointer at the sim's start
  (0x100177d4: mov ds:[record + 0x10], [0x10187xxx]); the slots hold the language table's lookups of English keys
  (0x100a0384: the key itself without a table). tools/ref/gen_radio_text.py lists the 274 records (src/radio_text.h);
  a few names carry two texts (the squad replies AVOSH001 / 004 / 007, AVOSR002 / 007 / 008, AVONENGE): the port takes
  the first.
- 0x10016aa0 builds the message's +0x34: the first record's text, then " " and the second's when it has one, then "."
  (0x1010ace0 / 0x1010ace4), 0x33 characters at most.
- 0x10016f28 with the voices off (0x1012d488 == 0 or hgsnd's flag 2 clear, the voices' level 0): the text, if any, to
  the message bar (0x1006a0ec(text, 0, 0x712, 0x32)) and the message's end (+0x2c) at the clock + 0x712; no text: the
  start gives 0 and the message ends.

## The gear lost (traced: 0x1005ca49, 0x100620b8, 0x1003ad72, 0x10036ea6, HG.EXE 0x402710)

- 0x1005ca49: alone (0x10131424 == 0) the player's destroyed vehicle goes straight to state 5; in a network game to 4.
- 0x100620b8, state 4: once, 0x10053302, 0x10148e1c = 1, view 1 (the track view); its eyepoint pan then turns by the
  frame's ticks x 0.25 (0x10036ea6 case 1: 0x100eb72c while 0x10148e1c and no 0x101316f8). State 5: the first frame
  sets the vehicle's +0x4d8 = the clock + 0x389, then view 4 (0x10037c73, rising over the wreck) each frame until
  then, then 0x10148e1c = 1 (the view stays 4: nothing sets another).
- 0x1003ad72 starts the gear-lost end only with 0x10148e1c set: "Exiting Mission Area..." and the end 0x16a ticks
  later (0x43e in a network game). 0x10131458 (Flee to Windows) takes the other path: the end at once.
- Flee to Windows (0x100308a8: 0x10131458 = 1): SimMain returns 0xff (its end: 0x10131458 ? 0xff : 0), and HG.EXE
  (0x402710) returns from WinMain on (char)result == -1: the game quits.

## The escape screen (traced: radio menu record 5 0x10118bb0, 0x10062baa, 0x100636da, 0x10062e8e)

- Record 5: window 0x10118b80 = fractions of the screen (0x3ae1, 0x30a4) - (0x10000, 0xb333) (made pixels by
  0x10075dd0: (147, 91) - (639, 335)), flags 0x11, background ESCAPSCR (+0x10; 'L' at index 2 at low resolution,
  'G' at index 7 with 0x1011fa40: ESCAPSCG), its rect 0x10118b98 = (0, 0) - (1, 1) scaled about its centre by the
  shape's canvas (frame 0's dword: width - 1 high, height - 1 low; ESCAPSCR 325 / 410) over the screen (0x10076501),
  made pixels, then moved across to the window's left (flag 0x10); font: 0x10062e8e sets +0x44 = DAT_107ca7e0 (the
  HUD font) for every record (the records' "SMALL6" / "BASE6X76" are replaced); colours 0x0c / 0x07 selected; 6
  rows; title 0x2e14, numbers 0x170a, handler column 0x851f of the width.
- The lists (labels from the language slots: MAIN MENU, Abort Mission, Monitor Brightness, Audio Ctrl, Combat
  Variables, Flee to Windows, Accept; BRIGHTNESS; AUDIO VOLUME: Music, Sound Effects, Voice, 3Dsound; COMBAT
  VARIABLES: Particles, Shadows, Multiple Lights, Joystick Auto Center; Off / On) and their item records are in
  src/escmenu.h. Handlers: 0x100645c0 a slider (SLIDEBAR / SLIDEKNB, low resolution SLLDEBAR / SLLDEKNB, at the
  handler column / 3 and the row + the font height; the knob at + value x (bar canvas width - 1) - (knob canvas
  width - 1) / 2; a step 0x199a by the item's digit, space or the keys 200 (+) / 201 (-), held to 0 .. 0x10000);
  0x10064deb a choice (its string at the handler column; the next / previous string). An item record: +0 flags, +4
  value, +8 its table (shapes / strings), +0xc the context, +0x14 get, +0x18 preview, +0x1c set (list state 4,
  Accept), +0x20 cancel (state 5).
- Brightness: level = ftol(value x 15) (0..15, default 8), hgsnd +0x44; the 8-bit palette goes through the gamma table
  0x107ca080 (0x1003cc10: row l, entry c = ftol((c / 63) ^ (1 / (l x 0.0625 + 0.5)) x 63)) by 0x1003cd04 when set.
  0x100b8edf expands each corrected six-bit channel by shifting two bits left. At the default brightness,
  the highest software palette value is 252.

## The gear editor's list pictures (traced: HGSHELL 0x1013804f, 0x1013281e .. 0x101348aa, 0x1011c6c3, 0x1011c3a9, 0x1011d8bd, FUN_100b2dac / 0x100b327c, 0x1010e952 / 0x1010e9cf, 0x100b31b6) - src/garagepic.c

- Each list item (FUN_100b2dac at B07BLIST) has a picture column (5, 0x19)-(0x65, 0x173) of the list and a text
  column (0x70, 0x19)-(0xce, 0x173); an item is as tall as its text or (0x65 - 5 + 1) x 3 / 2 (+0x12d, FUN_1008f240).
- The picture is the item's object, built once per id and kept (0x1013804f, the table at +0x17a56): the item's node
  tree of ODFs (code + suffix: TRHP / TRLP / TRRP / TRLR / TRRR / two attach points / TRSO for a torso, ENBP an
  engine, HDHD + EYE_HDHD a head, the arm / leg trees, a weapon's one ODF retyped by id, a left / right pair drawing
  its first variant through 0x1011cb18 / 0x1011ce6b). 0x1011c3a9 places each node's object from its parent: a root
  at minus the ODF's +0x118 (in memory +0x121; replaced by the place, FUN_1011d7ff), else its link's offset (+0x24 of
  the parent's k-th link for its k-th child) less its own pivot (+0xec); an empty node sits at its parent's place and
  hands its link on; an empty leaf is an attach point (it takes a link). Objects whose model starts POF / EYE / SOL
  are flagged 0x1000 and not drawn (0x1011d8bd); the root is turned 180 degrees (0x1011d8bd(0)) and placed at the
  item's view place (0x101b0012 / 16 / 1a, FUN_1011d7ff: not the editor's x 1.5).
- Drawn (0x100b3a.., the item draw) by the shell's camera (PTR_DAT_102045e0 = 0x10204500, the editor view's) over the
  view x 0 .. width - 1 of the column, y the entry's top .. bottom, in the column's window.
- The turner: B07's action 0xd is FUN_1010e952(0x32, the list, -1, 0, 3.0, 0) on message 0x20 (every pass), started
  (0x1010e48f, ftime) by action 0x10 on the screen's event 0 and stopped (0x1010e4cb) by 0x11 on event 1; each pass
  (0x1010e9cf) it turns every item of the list's current category but the one being dragged (0x100b31b6 ->
  0x1011d6eb -> 0x1004a555) by (0, 3, 0) x the milliseconds since the last pass / 50: 60 degrees a second about y.

## The gear editor's statistics panel (traced: FUN_100a7b0a, FUN_1016c0cc, 0x100a881e / 0x100a88e4 / 0x100a89b2 / 0x100a8a2f, FUN_100e8a17, FUN_100cd05f / FUN_100cd1fe) - src/garagepanel.c, garage_design_text

- B07CPRTY (501, 15)-(625, 28): "Combat Priority " (0x1022d878) and the level's name (0x101acda0 + level x 5).
- B07WEAPS, its inner window B07WINNR (501, 43)-(623, 141): the design's items of types 5 .. 10 in order, their short
  names (0x101aff98 + id x 0xaa), an item as tall as its text (FUN_100cd18b), font 9; FUN_100cd1fe colours by the
  item's option word's high half (0x1011b467): 0 -> +0xce (0x0f), 1 -> +0xcf (0xb7), 2 -> +0xd0 (7), else +0xc8
  (0xfe), from FUN_1013fa9f's FUN_100cd05f(..., 0, 9, 0xfe, 7, 5, 0xf, 0xb7, 7).
- B07STATS (FUN_100140a7, font 9, colour 0xfe) takes rectangle +0x104 B07SINNR (0, 0, 122, 114) for a design (and a
  torso, arms, legs, head), +0x114 B07SINNW (0, 12, ...) for weapons, +0x124 B07SINNE (0, 10, ...) for an engine,
  drawn as FUN_10032e5f. With nothing selected its text is FUN_1016c0cc: "\n\n" (the first operator+ of 0x0a and
  0x0a, 0x1016c2fd) "Strength: " a "\nMax Speed: " b x 6 " KPH\nSensors: " c "\nStealth: " d "\nLoad: " e "\nMax
  Load: " f (labels from 0x10172a24, ": " 0x1023d9c4). a = 0x100a881e (torso +0x2e and its options' +0x14; engine 0
  / 1 / 2 / 3 by HP < 600 / 750 / 950; arms +0x2e and options); d = 0x100a88e4 (torso +0x32, options' +0x18 and the
  armour step 0x1011a14e; engine option's +0x18 and +1 / 0 / -1 / -2 / -3 by HP < 400 / 600 / 750 / 950; head +0x32
  and its bits' options); c = 0x100a89b2 (head +0x36 and its bits' options' +0x24); b = min(0x100a73a0, 0x100a8a2f):
  0x100a8a2f sums torso +0x3a and options' +0x1c (a strider adding its own engine's and legs' with 0x10119e00's
  defaults), an engine's (int)sqrt(HP) and option's +0x1c, legs +0x3a and options' +0x1c, then 0x1011a099's step of
  load over capacity (> 1.26 -8, 1.2 -6, 1.15 -5, 1.1 -4, 1.05 -3, 1.0 -2), 0 without an engine; e / f 0x100a752f /
  0x100a7802. Checked: the stock Hunter gives the original's frame (refs b07_hunter: 2, 42 KPH, 1, -3, 6627, 6627).
- The HP spinner (B07HPSPN and its four buttons) and the type spinner (B07_TYPE, its arrows): hidden with nothing
  selected (FUN_10011726 / FUN_100126b0), both shown for an engine (FUN_1001170e / FUN_10012698), the type spinner
  for a weapon whose +0x3e is 2 .. 4.
- With an item selected the text uses its live options and armour (0x1016d114 torso, 0x10170721 engine, 0x1016eaaf
  arms, 0x1016f7f9 legs, 0x1016df7f head, 0x10171388 weapons). Load over capacity sets the structure multiplier
  to 0.75 / 0.6 / 0.5 / 0.25 above 1.1 / 1.15 / 1.2 / 1.26 (0x10119eed). The selected piece is outlined in green.
- Engine horsepower is limited to its stock value ±50 (0x100a93c3). Engine type offers Normal and Electric. Compatible
  guns offer the alternate ammunition choices at levels 2, 19 and 22 (0x100a9633). The casing can be set to 0 through
  the equipment record's armour plus the material bonuses (0x100a9352). Changing materials applies the difference in
  those bonuses to the design's pieces (0x100a9c39).

## Awards at the debriefing (0x100df8e4)

- The victory medal names come from 0x10256258. The port lists medals whose counters increased on the current
  debriefing, including awards from carried counters.
- The 22 saved flags tested by 0x10112695 are pilot abilities. For example, Armor Bonus 2 (0x100e0df9) requires
  Armor Bonus 1 and at least one critical zone destroyed (HGCAR +0x138). The accuracy and evasion checks divide
  integers before comparing the ratio. The launch applies the selected pilot's flags (0x10111ec1). In a capture
  with all flags set, the shell wrote 0xf, 0x1f and 0xeff in the GDF header at +0x30, +0x34 and +0x38.
- Both builders grant +5 or +10 armor and reduce skate engagement from 181 to 90 ticks for Skater. The version 1
  builder additionally applies speed, recoil, sensor and stealth bonuses (0x10050db8). The version 2 builder
  stores the component sums directly (0x1004f665 onward). The damage handler and firing routines use their own
  flag tests (0x1005b892, 0x100bb297, 0x100bb88d).

## The tour's scoring (traced: HGSHELL 0x100df8e4 from its asm, 0x1011275d) - src/debrief.c, front_mission_over

- 0x100df8e4 switches on HGCAR +0x10 (2 success; 0 / 1 / 3 / 4 the rest, jump table 0x100e211a) and tests the game's
  kind (0x1011178a: 1 for types 0 / 1, the tour). stat 11 = stat 12 first; a tour's stat 12 is the mission type B05's
  launch stored (FUN_100e2421 with var 0x17).
- Tour success (0x100dffff ..): the type's bonus 0x156d8 (6: 200, 7: 50, 8: 150); stats 4, 5 + 1, the bonus 0x15128
  + 100, stats 0x10, 0x11, 3 + 1, stat 0x19 = stat 0x19 << 6 | kills & 0x3f; the campaign stats by type (byte table
  0x100e2142, jumps 0x100e212e): 0: 0x15 + 1 and 0x16 + the kills; 5: 0x18 + 1; 7: 0x14 + 1; 0xc: 0x17 = the kills;
  stat 0x12 as the story's (0x100e01eb).
- Any tour outcome: the done objectives of order 1 / 2 pay 100 each (0x100e12df: 0x156dc / 0x156a8), every kill 50
  and every death -50 (0x100e143b: [-0x1567e] u16 x -50); stat 0 + bonus + kills + deaths + type bonus + objectives
  (0x100e145b). The story's best-kills test (0x100e1398) is the story's only.
- Tour failure (0x100e118d ..): stat 0x10 + 1 when it equals stat 11; stats 0x11, 5, 0x12, 0x13, 0x17 = 0; stat 3 + 1
  (tour only, 0x100e11fc); stat 0x19 << 6; the type's campaign stats 0 (0: 0x15 and 0x16; 5: 0x18; 7: 0x14).
- A counted success (tour, or the story's first) counts the record's medal counters (+0xac + i x 4, 0x1011275d) by
  the faction (0x10111766, [-0x15480]): faction 1 counter 2 once a kill, counter 0 for types 6 / 8; faction 0
  counter 8 once a kill, counter 6 when stat 7 is 0x12 and counter 6 is 0. 0x1011275d: counter i + 1; five of 2 make
  one of 3; five of 8 one of 9, four of 9 one of 10; counter 6 is set to 1. The pilot ability flags are processed
  afterward (0x100e0679 .. 0x100e0fe3).

## B04's second branch (FUN_100fcfcf)

- A game with missions (stat 3) whose last wasn't won (stat 5 < 1) gets one mission type, drawn with the CRT's rand()
  (FUN_10034fab): rand() % 2 == 0 keeps stat 11's first type, else an inner draw: 0: 0, else %4 -> 1 / 7 / 2 / (level
  0x1a ? 9 : 0); 1: 3, else %3 -> 0 / 4 / (0x1a ? 9 : 3); 2: 1, else %2 -> 7 / (0x1a ? 9 : 7); 3: 1, else %3 -> 0 / 4
  / 5; 4: 0, else %5 -> 4 / 7 / 2 / 1 / (0x1a ? 9 : 0); 5: 5, else %3 -> 1 / 2 / 7; 6 and 8: 1, else %2 -> 7 / 2; 7: 7,
  else %3 -> 2 / 1 / (0x1a ? 9 : 7); 9: 1 or 7; others %3 -> 2 / 1 / 7.

- A scratch 1.2 session created no RAN or history files when entering Mission Command. Accept generated the
  bundle before opening the briefing. 0x10106b18 copies the selected region from variable 0x19 to the map.
  0x100af3a6 draws the archived B05SGEAR icon centred at x = left + region * floor(width / 17) and
  y = top + floor(height * front[region]).

## B01, B08, the briefing map (FUN_101398eb, FUN_10145504, FUN_10112881)

- B01's info boxes (FUN_100ebab2 -> FUN_100ebbde, as the list's selection changes): FUN_100140a7 boxes 0x1d (314,
  135)-(410, 158) missions (stat 3), 0x1f (430, 135)-(526, 158) kills (stat 6), 0x21 (314, 74)-(521, 96) the rank's
  name (0x10254808 + stat 2 x 0x10, built by 0x100e7725), 0x24 (353, 187)-(457, 206) the allegiance ("North"
  0x10254d60 / "South" 0x10254778 by FUN_10111766), font 9, colour 0xfe. The unit panel (FUN_100ebf4b: picture 0x26,
  the unit's insignia 0x5e + unit, its requirements and perks in font 7) isn't done.
- B01's accept also runs FUN_100d8d94 (string vars 0xb / 0xc the two faction strings 0x10253f28 / 0x10253fc8 swapped
  by FUN_10111766, var 0x27 = 10 / 9 - the multiplayer side's) and FUN_100f4c3e (FUN_1013804f preloads screens'
  resources): no visible effect in the tour.
- B08 (FUN_10145504): the name entry FUN_10013137 at (72, 43), 173 x 22, 15 characters. The allegiance spinner
  (FUN_100edc85 -> FUN_100edcdd, var 0x29): var 0x29 zero only North (1), else North (1) and South (0). The unit
  spinner (FUN_100edd82 -> FUN_100edde3, when the allegiance or var 0x29 changes): var 0x29 zero only unit 1; North
  units 0..3 (pictures 0x5e..0x61), starting on 1; South 10..12 (0x68..0x6a), starting on 12.
- FUN_10112881(e): the story copies campaign entry e's front line into the record (+0x324); every kind then draws the
  record's. The random mission's briefing map shows the tour game's own front line.

## The shell's text table (FUN_1018aca7, FUN_1018b200, FUN_1018c099)

- The shell reads LANG.INI's "shell file" (shell.txt) from the game folder into a sorted table of [ENGLISH] /
  [TRANSLATED] pairs; FUN_1018c099 / FUN_1018c0e5 look a string up there (bsearch, strcmp) and keep it when absent.
  The English release ships no shell.txt, so every lookup gives the English text back: the port's English strings
  are what the original shows.

## Options

- B64's Graphics Type (0x100e3c57): hgsnd +0x58 = the item (-1 MCGA, -2 Software 640, 0.. the Direct3D devices) and
  +0x48 = "mcga.dll" for item -1, else "vesa480.dll". The port offers Software 640 and its 3D look as device 0
  ("Direct3D": the original lists the system's devices) and starts a mission in the matching look.
- Textures Off (hgsnd +0x14 / +0x18 / +0x34): 0x10086b2c / 0x10086bd1 set render flags 0x100 / 0x200 / 0x800
  through 0x10026ed5 when passed zero. The draw-word builder (0x10026b9b) converts ordinary textured kinds to 0x1000
  with light scale 255. The draw callback (0x1008c0fe) adds each vertex's light row to the material's ramp from
  0x10026e58. PALG slot 19 replaces slots 0–11 (0x100c1558), and the scenery light takes `gambient` and
  `gintensity` (0x1008d277). DX5DRAW uses the fixed palette from the resulting slot 0 (0x100b8e40) and applies
  infrared through the vertex tint. The horizon uses indices 192 and 223 and skips its texture (0x1008fa09).
  The cloud layer still uses its own Sky switch at 0x1008fa81.
- 0x100018cf substitutes WG for WX when the draw flags are set. The supplied alternate frames are XELs, used
  by the port's software renderer. The original also substitutes texture slot 0 during material loading
  for selected model prefixes (0x100c6017 through 0x100c6742).
- B63's return: FUN_10019126 runs the game object's (the shell's +0x44: FUN_1011e6cb, 0x365b bytes, vtable
  0x101c5bc8) second method FUN_1002abb8: an open multiplayer session closed (dpDestroy, the result kept at +0x3c).

## The multiplayer screens (traced: HGSHELL FUN_101377e4's states, FUN_1014a59f, FUN_1015e872, FUN_1015e34f, FUN_10161c82, FUN_10162415, FUN_1015118b, FUN_1015d831, FUN_101581dd, FUN_1015af7c) - src/mpscreens.c

- B01's accept with a multiplayer game goes to state 0x15 (0x10139f9e: FUN_100e8f73's multiplayer arguments d / e =
  0x15). B21 (0x15, FUN_1014a59f) is a popup (B21UNDER SHP at MPLOC (170, 98)): its list holds the connections the
  session layer found, one per slot 0 .. 3 whose record has +0xae & 1, their name the record's +0x8c; the item's
  value is the slot's state: 0 IPX -> 0x3a, 1 Internet -> 0x32, 2 Modem -> 0x17, 3 Null Modem -> 0x1c. The slots
  are filled (0x1002e1xx, around 0x1002e27a) by the comm DLL's name: "Internet" 1, "Null Modem" 3, "Modem" 2, "IPX"
  0 (the ANET folder: WINETS2.DLL, WIPX2.DLL, WMODEM2.DLL, WSERIAL2.DLL). Accept: var 0xb = the item's value
  (FUN_100181c5), var 1 = 1, go to var 0xb; cancel: back to B01.
- 0x3a (B58, FUN_1015e872) and 0x32 (B50, FUN_1015e34f) are action screens: the session layer opened
  (FUN_100d3e35 / 0x100187b9), then 0x24 (IPX) or 0x3b (Internet's server list B59); on failure string var 0x13 =
  the error, var 2 = 1, the message popup 0x4a. B59 (FUN_10161c82): accept connects to the selected server and goes
  to 0x2d (B45, the Internet lobby); B60 (FUN_10162415) is the channel list.
- B36 (0x24, FUN_1015118b), the LAN lobby: create (0x359) -> 0x31; join (0x35d) -> FUN_100da0fa(0x2f, 0x45, 0xd) the
  selected session joined, 0x2f; channels (0x361) -> var 0x24 = 1, 0x3c; barracks -> 3; build -> var 1 = 5, 7;
  abort -> 1. A timer action every 0x1388 ms (FUN_10016668(0x1388)) refreshes the lists.
- B49 (0x31, FUN_1015d831) is a popup (LOCXY (192, 116)): the game's name, password and total missions; create hosts
  the session (FUN_100d2c22 / FUN_100d37b7 / FUN_100d2b6f) and goes to 0x2e.
- B46 (0x2e, FUN_101581dd) the host's setup (enemies, allies, reject, the mission and its description, the gear,
  chat, encrypt, launch, abort); B47 (0x2f, FUN_1015af7c) a joiner's (ready instead of launch and reject); their
  errors go to 0x4a with var 0x3b = 2.
- B24 / B25 (0x18 / 0x19) are the same pair for the direct links (modem B23, null modem B28); B39 (0x27,
  FUN_10152777) is the multiplayer debriefing (status, objectives, statistics, the after-action text; abort sets var
  0x29 = 2); its death movies are state 0x4b (FUN_1016b0fa).
- The multiplayer missions: FUN_1006540f builds the random mission generator for multiplayer: +4 = 2 (the 'M'
  templates), +0x18 the type, +0x1c the side, +0x6c (and +0x70 = !+0x6c), the threat +0xa8 / +0xac, the front line
  at +0xd0. FUN_1011f0bf (the session's message pump: "has entered the room", "killed", "scored a hit on" ... through
  the language table FUN_1018c099) calls it for the session's type (+0x1077) with (side, +0x6c) = (0, 0), (0, 1),
  (1, 1), (1, 0). M99MSCN1 (free for all) includes start00 .. start07 (a nav each) and en00star .. en07star (the
  players' records, written by the shell: not traced; only EN00STAR.BWD / EN01STAR.BWD are named in HGSHELL).
- The simulation's destruction notices use the victim's name and the phrases from 0x1009968d / 0x100996a5.
  At 0x1003342f and 0x100363be, self-inflicted and uncredited destruction share the plain notice. A kill credited
  to another player also names that player. The sim reads the two phrases from the configured `sim file` in
  `LANG.INI`, using the `:ENGLISH:` and `:TRANSLATED:` text blocks with built-in English when they are absent.
- The generated ground (RANDMESH, a copy of an Mnn_GRND record) and the Mnn_GRND records sit inside a BLKX block
  (scale 1, turn 0, a position such as (-15000, 0, 25000)): their OBJs are the ground too (the port took a BLKX in a
  ground record as not ground; no story mission's ground changes).

## Point lights (traced: 0x1001b3a1, 0x1004b275, 0x1004b2e1, 0x1004b193, 0x1004b44a, 0x1004b7f3, 0x1004bad6, 0x1009250c) - src/world.c

- The vertex record (0x58 bytes, the mesh's +0x30 + 0x18): +0..+8 the model position, +0xc..+0x14 the world position
  (0x1000421b: M v + T, rewritten when the object moves, 0x10095797; 0x10092667 subtracts the eye from it), +0x30..+0x38
  the model-space normal, +0x3c the intensity (then the colour sums in its upper bytes), +0x29 bit 2 lit this frame.
- 0x1009250c takes six floats (position, normal; the decompile shows four): with 0x107c276c set it is
  dot(normal, 0x107c2f84..) (a direction); clear, d = 0x107c2f84.. - position, all |d| under 1e-7 (0x101035e0) gives
  0x7f, else ftol(dot(normal, d) / |d| x 128 (0x101035e8)), held to -127..127.
- An effect takes a light when 0x1001b3a1's flag is set and the effect found a slot: kinds 1 / 2 / 6, 0x24, 0x3d /
  0x40 / 0x41 / 0x42 / 0x44 / 0x45 always; 0x3b, 0x3e, 0x3f, 0x43 / 0x46 / 0x47 / 0x48 only off a vehicle and on a
  strike flagged 0x400 (combat_effect_light). 0x1004b275 (nothing with 0x10118194 off) takes a record off the pool of
  0x100 (0x107c2fa0, 0x4c bytes; the list 0x10138d14 in taking order), age +0x48 = 0; 0x1004b2e1(slot, 0xf): the strike
  point at +0x14..+0x1c, type 1, radius +0x3c = 20000.0, life +0x44 = the effect table's +0 (gear_effect[].gate).
  0x1004b193, once a frame: each light whose life isn't -1 ages by the frame's ticks (0x10130770) and is freed past it.
- 0x10118194 is 1 at load; 0x10086a8e -> 0x1004b2c4 sets it from hgsnd.cfg +0x2c (B64's multiple lights).
- 0x1004b44a, per object drawn: each light's +0x20..+0x28 = M^T (light - the object's position) (model space).
- 0x1004bad6's last pass runs with 0x10118194 on, 0x1011fa24 != 3 and either (fog off - 0x1014b9b0, SKYGND's fogswitch -
  and the software look, 0x1014a5e8 = 0) or (3D, the polygon not a sequence kind 0xb000 .. 0xe000). For each light:
  0x1004b7f3 needs one of the polygon's vertices' world positions inside the light's box (position +- radius, each
  axis, inclusive); then 0x107c2f84.. = the light's model position minus the polygon's first vertex's model position
  (+0..+8), "near" when every component is under 1e-7 (0x1010113c); each vertex not yet lit this frame whose intensity
  is under 0x80 takes 0x80 when near, else 0x1009250c(its world position +0xc, its model normal +0x30) with 0x107c276c
  clear, and adds it when positive (the colour sums take 0xff). The spaces are mixed as written: (model light - model
  first vertex) - world vertex, dotted with the model normal. Then the usual end: x 2 in 3D, held to 0x80, scaled.

## The view's roll (traced: 0x100373fc, 0x10052411)

- In the cockpit (0x10148e1c clear) the camera's roll is the eye object's roll / 10 (0x100eb744): 0x10095133 ->
  0x10052411 takes the object's matrix apart as pitch = -asin(m5), yaw = atan2(m2, m8), roll = atan2(m3, m4) (R = Ry Rx Rz
  as 0x10051fb0 builds it). The pitch and yaw are the vehicle's +0x60 / +0x64 plus +0x6c / +0x70 (the tilt and twist).

## The damage nibble (traced: 0x1005c1f8, 0x1009630b, 0x10026610, 0x100c1152's PLNT)

- 0x1005c1f8, after a hit on zone z: level = 15 - ftol((internal x 0.5 + armor x 0.5) x 3.0 / the zone's +0x38) (+0x38 the
  zone's (internal + armor) / 10 as built), and 0x1009630b raises the object flags' 0xf0 nibble (object +0) to it on
  the vehicle's parts whose +0x26 is z (never lowers it).
- 0x10026610, after 0x1004bad6, for a polygon of an object flagged 0x100 or 0xf0 == 0x50 (+2) with nibble n > 0 (and
  0x1011fa24 != 3): with PLNT header +0x3c set (0x10130834; 1 in every shipped mission) the shade 0..7 takes
  ftol(n x (15 - shade) / 15) and each vertex's row (low byte) ftol(n x (15 - row) / 15): rows move towards 15 as the
  zone is wrecked. With it clear: ftol((16 - n) / 16) = 0, so the rows and the shade go to 0.
- 0x50 is put on a part's object by 0x100963c2 (0x10096474: a destroyed zone with 0x1005ab68's last argument set; also
  0x1001e89f); the 0x100 on vehicle parts has no setter found (0x10003d68's callers: 0x1002cc03 an attached object,
  0x1002f02b the 0x107cb500 objects from their +0x74 flags).
- 0x100964e4 takes the destroyed zone's subtree. 0x1001e89f takes a free entry from the 128 detached-object
  slots and a shared flight body, starts 0x1001e76f's random throw from the current pose, and sets flag 0x50
  through 0x10095980. Zone-zero descendants and parts originally marked 0x70 take the immediate cleanup path.
  0x1001eb67 expires the dropped objects after 1810 ticks during play. The port transfers the existing part meshes
  to its effect pool and applies the damage nibble in the two lit looks. Projectile damage to loose objects
  remains unimplemented.
- INPUTW.MAP maps P to pickup_drop_wpn. At 0x1005f85a it starts a crouch, and at 0x1005fa63 it waits for the
  animation's held middle pose. The action is latched for the crouch. 0x1002c9c5 releases a WRF or WBZ mesh and
  saves the weapon record in a list, placing voluntary drops on the ground. 0x1002d0ea finds the newest gun
  strictly within 1000 units of the gear's origin, skipping the one just dropped. 0x1002cc03 attaches it to
  RAHN and restores its ammunition. The port transfers the rendered object and the muzzle record as well as
  the combat slot. The arm and torso destruction paths in 0x1005a9c6 can also release a weapon. Its flight
  body returns to the shared pool when it settles, leaving the gun in the world as in 0x1001eab0.
- 0x100012c5 (re-checked): the software branch hands I76DRAW row << 3 (no | 7), the 3D branch row << 3 | 7.

## The near plane and the cockpit's own vehicle (traced: HGSIM 0x100b8496, 0x10092667, 0x10090d53, 0x10037a72)

- The camera's +0x3c is the near plane: 0x100b8496 sets it to half the view's width x 0.5 + 1 (161 for 640 wide);
  0x10092667 clips polygons at z >= +0x3c. View mode 1 (the track view) saves it and uses 8 (0x41000000) while it lasts.
- In the cockpit (0x10037a72 sets 0x101316f4 = 1) the draw of the player's own vehicle (0x10090d53: its record's
  +0x24 the player, flag 0x100) draws only its object +0x490 and what hangs from it, with +0x3c = 8 for that draw:
  +0x490 is found by name at load, "dum_rash", else "rash" (0x100c4c8e / 0x100c4cd8 -> 0x1004dfa3): the right arm.

## The scene test's reach

- 0x100229d9 tests every object; vehicle parts reach far from the vehicle's origin (the Orca 1,634, the Raptor 3,995,
  v23vgun1 4,509, Draco 2,709, v60wfish 2,328), so a port-side cull must use each vehicle's own reach.
- Vehicle and structure rays use the posed WTB polygons after bounds rejection. The vehicle's render visibility
  is independent of shot collision, so the player's full gear can be hit in cockpit view.

## Running the original for reference (findings from Windows 98 / Wine attempts)

- **Direct mission launch.** HG.EXE with any command line skips the shell and starts the sim directly (0x402710). The sim
  parses the command line at 0x100201d0:
  - Switches: `/d3d`, `/3dfx`, `/8bit`, `/16bit`, `/high` (vesa480.dll), `/low` (mcga.dll), `/grid`, `/nogrid`,
    `/griddraw`, `/onegrid`, `/lutdump`, plus single-letter options.
  - A word without a switch is the scene, e.g. `HG.EXE m01_scn1 /16bit`.
- **CD check** (0x10087460). The first CD drive must hold disc 2: the sim looks for `\video\B51MOVIE.AVI`. Without CD
  audio tracks it warns "Cannot acquire audio CD device" and carries on.
- **Files the shell writes at run time:**
  - `USERSTAR.BWD`, the player's squad (shell 0x100ff1e6).
  - `inputw.map`, copied from `SIMx\INPUTW.MAP`.
  - `hgsnd.cfg` / `hgdif.cfg` / `hgnet.cfg` / `hgprm.cfg`.
  - `DLLFILE.INI`, which names the renderer plugin for the sim to load (0x1002b336 -> 0x1002afcd).
- **USERSTAR.BWD** holds GPS gear-placement records (the missions' layout, above):
  - `+4` group (0), `+5` 1 for the player's record, `+6` role (0 = the player, 2 = a wingman)
  - `+0x16` index
  - `+0x18` flags: 0x4006
  - `+0x1a` 0x400 for the player, 0x480 for wingmen
  - `+0x1c` gear name (`USERGEAR`, the player's gear file, also written by the shell)
- **Intro movie.** The shell's intro is `B51MOVIE.AVI` (Indeo 5). The disc 1 installer supplies and self-registers
  `Ir50_32.dll`.
- **Wine:**
  - HG.EXE frees ANET2.DLL in a `while (FreeLibrary(h))` loop (0x40133e), and the same pattern runs after the sim
    returns (0x402615). Wine never returns 0 for a statically imported DLL, so the loop never ends; a local test copy
    with those two jumps NOPed gets into the sim.
  - The sim then calls a null pointer early in start-up (not yet located). Wine has no A3D (COM class {d8f1eee0-...}),
    so the sound path is the main suspect.
- **Windows 98 under QEMU:**
  - The 8-bit path hit "fatal exception 06" during the mission load. INFERRED: the VFX VESA driver's BIOS calls on the
    emulated Cirrus card.
  - The 16-bit run didn't finish before the session's time limit.

### Working Wine recipe (reference captures)

The original runs mission 1 in the 8-bit software renderer under Wine 9 (first frame 2026-11-10):
1. Game folder = the 1.2 install. Add `inputw.map` (from `SIME\`), the shell's `hgsnd/hgdif/hgnet.cfg`, and a
   `USERSTAR.BWD` with one player GPS record: `tools/ref/mkuserstar.py` writes it from mission 1's scene record.
   (`CHARINFO.HG1` isn't needed for a direct mission start.)
2. `DLLFILE.INI` = `i76draw.dll`. SimMain asks for RASTER device 0 when neither `/d3d` nor `/3dfx` is given. With
   `renddraw.dll` the plugin's function table stays empty and the sim calls a null `SetState` (0x10070c42,
   `(*0x107ee400)(7, 0)`).
3. Disc 2 mounted as the first CD drive (Wine drive type `cdrom`).
4. A copy of HG.EXE with the `FreeLibrary` loops at 0x40133e and 0x402615 NOPed (Wine never returns 0 there).
5. `HG_TEST.EXE m01_scn1 /8bit`. For Direct3D, use `/d3d`, set `DLLFILE.INI` to `dx5draw.dll` and set
   HKCU\Software\Wine\Direct3D `renderer` to `gl`. Xvfb with GLX and Mesa works with both renderers.
6. Wine relocates HGSIM.DLL (to 0x1810000 or 0x1910000): take the base from `/proc/<pid>/maps`.
   `tools/ref/origstate.py <pid>` prints the player's position, heading and the eyepoint from the running game.
7. The shell (`HG_TEST.EXE` without arguments) in a fresh Wine prefix: drive D: = disc 2's files, typed "cdrom"
   (HKLM\Software\Wine\Drives), HKCU\Software\Wine\Direct3D "renderer" = "gdi", and a 640 x 480 virtual desktop
   (HKCU\Software\Wine\Explorer "Desktop" = "Default", Explorer\Desktops "Default" = "640x480"); otherwise its
   8-bit DirectDraw screen stays black under Xvfb. xdotool clicks at screen coordinates drive it (game selection
   accept, the hub's briefing door at (213, 440), build at (565, 63)); `import -window root` captures it. HGSHELL
   loads at 0x1910000: its data at 0x1910000 + (address - 0x10000000) in /proc/<pid>/mem.

### Gear editor internals (HGSHELL; src/vdf.c, src/design.c)

- VDF (FUN_1005a7b8 / 0x1005ab24 / 0x1005af22): keywords #VDF #VERSION #NAME user pre optional group AND OR ; { }
  (0x1020b358; a ';' inside a token is split off). A node: kind (user 3 / pre 4 / optional 5), class, optional label,
  then ';' or '{' children '}'. Every node but class "group" becomes a 0x438 record in preorder (a group's children
  join its parent's): +0xc = (kind == pre), +0x14 the class, +8 the class's segment id in the table at 0x10206a30
  (0x42 x 0x44: none, torso, hips, head, arm, ... , group; -1 when absent), +0x78 first child, +0x54 next sibling.
  Checked against the archive's 45 editor GDFs: every record's links, and every empty record's +8 / +0xc.
- An equipment item's node tree (the picture builders 0x1013281e torso, 0x1013319a engine, 0x10132da5 head,
  0x10133416 arms, 0x10133d1d legs, 0x10134291 weapons, 0x101348aa a left / right pair): ODF nodes (code +
  suffix, or a literal name: EYE_HDHD, SOL_LLFT ...) and empty nodes (attach points, numbered in preorder); arms and
  legs have an empty root whose children are the two instances. 0x1011c6c3 makes the item object.
- ODF in memory (0x1005c21d): 9 bytes of name, the file's first 300 bytes from +9 (+0xd the file's +4 type, +0x11 its
  +8, +0x15 the models, +0xd5 0x2c bytes, +0x12d the link count), the links, then the file's 0x6c-byte tail at +0x135
  (its first word a slot class: 0x48 / 0x49 torso weapons and 0x28 arm weapons get a specific slot type by id range
  in 0x10134291).
- The design (FUN_100bec8a drops an item: per instance a node attached to the parent instance's n-th attach point;
  0x100c0a61 rebuilds a design from the GDF's trailing data). Writing (FUN_100c04e5 -> 0x1005b80c): the VDF's
  records cleared (0x100c01c9) and filled per instance (0x100bfa60: a part record takes its ODF's type, the zone by
  type, name, models, 0x2c block and links; weapons go by their slot type with a POF child from the table of
  POF_AWLA, AWRA, EWEN, HWLH, HWRH, TWLL, TWLU, TWRL, TWRU (0x101366b1, each POF's models named after it); grenades
  0x79..0x7b put POF_HWLH in their slot); one equipment record per instance in preorder (0x100bf681: kind by type
  and slot, id, armour, options, +0x64 / +0x68 the design's two bytes); striders add six fixed records; then the
  gear block (version 2, name, count, class 1, side) and the trailing data: the two bytes, then per item 0x12 bytes
  (id << 1 | variant bit, the parent instance's preorder index or -1, a pointer, four attach-point bytes, armour,
  options).
- Dropping (0x100c515d): a dragged torso / strider (its item object has a skeleton, 0x1011d33e) clears the design and
  becomes its root; anything else is offered to every item of the design (0x1011d0d2): each of its instances takes
  the target's first attach point (0x1011c3a9 numbers them: the empty leaves in preorder; their classes are the
  parent part's link +0x30 count, +0x34 the classes) listing its root type (type 0x49 also takes 0x22 / 0x24); a pair
  tries both variants and keeps one by the points' occupants; the target whose point projects nearest the mouse wins
  (0x100c5659), and what was on the point goes (0x100bf1dd). Clicking the model selects the item whose polygon is
  nearest under the mouse (FUN_100c0cb2, 0x100c0efb); delete piece removes it (0x100a9db6 -> 0x100bf2c0); clear asks
  (0x1023d828) and on yes empties the design (0x100a8bbf -> 0x100c0c6a).
- The equipment table has 470 ids (0..469; the last the Naga's shoulder weapons), in the shell and in the sim.
- The internal option groups change equipment records for the torso, head, arms and legs. The original option
  descriptions and availability are generated from HGSHELL. The port stages edits in its Details panel, then
  rebuilds the design when accepted. The editor's own Accept writes the GDF and records the selected gear in the career.
