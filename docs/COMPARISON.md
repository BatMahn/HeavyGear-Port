# Original vs port: reference comparisons

Reference frames come from the original 1.2 running under Wine (recipe in RE_NOTES.md, "Working Wine recipe"). The
player's state is read from the running game with `tools/ref/origstate.py`.

## Player starts (v0.4.0)

| Mission | Original: gear x, z, heading | Port: start navpoint |
|---------|------------------------------|----------------------|
| 1 | -26279, 70690, 180 (WPPL00) | same |
| 2 | 9217, -123110, -51 | same |
| 5 | 27463, 122162, -150.1 | 27463, 122162, -150 (START) |
| 10 | 6202, 106266, 173 | same (heading -187 = 173) |

The eyepoint in mission 1: (-26279, 489.6, 70641.7), heading 180, pitch 0. The port's: (-26279, 490, 70642).

## Earlier Software comparison, missions 1, 2, 5, 10 (I76DRAW)

- Geometry lines up in all four: hills, valley and horizon in the same places.
- In mission 1 the far right hill read (117, 45, 27) in retail and (111, 59, 42) in the earlier port.
  The near ground read (115, 60, 29) and (97, 55, 26).
- Mission 2: both hills black in shadow, as in the original (left hill 63,37,18 vs 69,37,20).
- Mission 5: the hills black; ground 87,83,56 vs 88,83,56. The trees on the ridge differ in placement (KNOWN_ISSUES).
- Mission 10: the ground beyond shadedist (15,000) darkens to row 4 in both; near ground 193,203,213 vs 207,220,231.
  Near the start the left slope differs.
- Sampled in the running original (mission 1): flat ground at row 18 near the player, rising with the fog to row 31
  by 72,000 units, as the traced formula gives.

## Earlier 3D comparison, mission 1 (dx5draw, Wine + Mesa)

- Captured during the gear's start-up (eye pitched 18 degrees up); compared at the same eye.
- Ground 167,89,38 vs 171,92,44; the lit right hill 175,53,24 vs 176,57,30; the shaded left hill 132,68,30 vs
  172,87,43. The December 2026 capture below repeats the shaded-hill comparison at the normal cockpit pitch.
- The earlier capture also showed a sky difference. The comparison below covers the current cloud rendering.

## December 2026 reference pass

A temporary luma table encoded each row with its own colour in the retail Software renderer and the port. At
640×480, the port now matches the original's row 18 on all 23,100 sampled pixels of mission 1's foreground patch.
Across the lower-left comparison region the match went from 8,247 to 122,654 of 124,132 pixels. In mission 10
the corresponding region went from 520 to 67,948 of 124,404 pixels, with remaining differences across slopes.

The 32 campaign and four training missions reached a cockpit frame in retail Heavy Gear 1.2 under Wine and in the
port. Scripted wins exercised all 32 campaign transitions through the final cutscene request. The stock game
data tests also exercise the first mission’s wind turbine and radio mast wreckage, mission 18’s landing ship
and mission 21’s cable sequence. The Direct3D comparison used the stock Jaguar to enable infrared.

| Mission 1 infrared region at 640×480 | Retail DX5DRAW median RGB | Port CPU median RGB |
|--------------------------------------|--------------------------|---------------------|
| Mid-sky at (280, 180) | 74, 210, 123 | 78, 207, 122 |
| Horizon at (290, 230) | 99, 210, 156 | 100, 208, 153 |
| Near ground at (335, 403) | 49, 85, 8 | 45, 79, 9 |

The samples are 11×11 pixel regions. Texture filtering and position account for some variation between captures.
The Direct3D look’s infrared toggle also ran with Vulkan, the Wide HUD and 4× antialiasing at 1280×720.

With Textures Off, the Direct3D look takes its terrain palette from PALG slot 19 and uses the mission's Gouraud
lighting settings. At (320, 345), mission 1's ground reads (90, 117, 140) in retail versus (96, 120, 144) on the
port's CPU renderer. Mission 10 reads (222, 231, 247) versus (223, 231, 243). The retail capture uses a 16-bit
display surface. Mission 1's Software look uses the same palette with the original Software lighting.

In a generated Tour of Duty mission, the original Hunter stopped at Z 76,639.71 when driven straight toward the
cargo ship. Its world box starts at Z 76,885, and the Hunter's 245.27-unit movement radius gives a stop at
Z 76,639.73. Both builds now stop at the front of the ship on the same approach. A separate stock tent test
checks that projectiles pass through the empty space above the sloped roof.

A generated Free for All round ran through the native LAN menus with two players. After one player
self-destructed, the host completed the round and the guest failed it. Both debriefs showed scores of 0 and −1.

At the mission 1 cockpit's normal pitch, a 70×16 region of the shaded left hill at (100, 218) reads (132, 77, 41)
in retail Direct3D versus (129, 71, 48) in the earlier port capture. The Direct3D texture conversion now packs
the original 4-bit colour and alpha channels before filtering. On the right hill at (420, 218) in a 31×11 region,
the median in retail is (173, 53, 25) versus (172, 54, 26) with the 4-bit textures and (170, 57, 33)
with the earlier 8-bit textures. The port readings use a still camera at the same cockpit position.

The satellite map label matches the original green glyphs pixel-for-pixel at 640×480 in missions 1 (180.0)
and 24 (128.0). For a negative engine heading, retail mission 2 reads 309.0.

In a two-player Strike round, the host completed the optional elimination objective when the guest
self-destructed. The round continued with the strike objective still pending. When the host also
self-destructed, both players failed the mission and both debriefs showed a score of −1 for each player.
