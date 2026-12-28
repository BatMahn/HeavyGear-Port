# Known issues

The port plays the story campaign, training, Tour of Duty and LAN multiplayer. `docs/RE_NOTES.md` records comparisons
with the original binaries. This file tracks remaining gaps and differences.

## Player gear

- The player uses the original ground-contact threshold for drive acceleration. A mission-one Hunter replay
  matches the original with its recorded frame timings. AI movement advances in single ticks and uses a simpler ground
  test.
- A gear at zero throttle creeps at top / 512 when turning or aligning its feet to the torso. The port adds lateral
  travel to the Shift + arrow animations at half forward speed. This speed is an estimate. The traced retail
  movement code did not show how to translate the pose into travel.
- Movement collisions use swept vehicle radii and rebound from scenery boxes or polygons. Hard impacts can damage or knock down
  gears. Mine contacts apply the original rebound and leg damage. Gear and vehicle impacts can kill infantry.
  Other special-object collision cases remain incomplete.
- Shots and the targeting reticle test the posed polygons of vehicles and structures. Detached parts tumble and
  expire using the debris simulation. Single-player handheld weapons can be dropped, exchanged and recovered.
  LAN rounds currently use the starting loadout throughout the mission.
- The original calls for effect 0x19 at builder mount slots 4 and 5 during a jump-jet burn. The supplied effects
  table lacks that kind. Jet movement and burn audio play in the port.
- The mouse sensitivity of 0.25 degrees per pixel and the gamepad axes' sensitivity and dead zones are port choices.
- The AI's vehicles step every tick without the original's 1/16 velocity dead zone (with one tick a step it would hold
  them still).

## AI

- The original's mode rules, combat states (cover included), obstacle probe, aircraft altitude, torso weave, twist and
  tilt, fire at structures and weapon choice are in. AI decisions still update once per simulation frame.
  The probe allows a walkable object with a flat polygon, as traced. The drawn torso twist uses the vehicle's frame.

## HUD and views

- The F8 satellite map uses the original terrain and contact outline colours. Special scene material and animated
  effects cases in its polygon callbacks are still missing.
- Software infrared fades to the original mission palette. Direct3D infrared tints the materials before fog.
  Enhanced vision uses shaded, depth-tested terrain and objects with the original low-light palette colours.
- The radar, compass, MFD cycling and saved HUD commands start unassigned, as in the original. Several
  cycled MFD windows lack an active renderer in retail 1.2. The secondary camera views use their original
  viewport and the port's scene renderer.
- Flight sticks use SDL device profiles for calibration and button mappings. SDL gamepads use their standard mapping.
  Auto Center controls the behavior of the flight stick’s torso axes.
  The Shadows option controls vehicle shadows. Shadows from projectiles and temporary lights remain incomplete.
  3Dsound shows Off.
- The free eye (view 2) is debug-only in the original; the port's Ctrl+` free camera stands in.

## Rendering

- The Software look uses the retail luma table indices. Lighting gradients and texture sampling can still differ,
  particularly on mission 10's slopes.
- The Direct3D look can differ from retail in ground texture colours and filtering. The shaded hill in mission 1
  has similar brightness in the current 640×480 comparison at normal cockpit pitch.
- Detached parts use the original damage light adjustment in the software and Direct3D looks. Other object flags
  that enable damage lighting remain incomplete.
- The unused `M27_GRND` record references 45 ground tiles in MechWarrior 2's older layout. The port can parse them
  for inspection. Mission 27 uses `M26_GRND`, whose 81 tiles all load.
- Software rendering uses the supplied WG animation frames when Textures Off selects a WX effect. Other
  per-model material substitutions remain incomplete.

## Front end

- The gear editor shows internal options in a compact Details panel. The original's component cutaway artwork
  and layout are missing.
- Briefing narration shows the supplied 3D scenes. Mission 3's mountain starts outside the viewport and can be
  brought into view with the arrow keys.
  The second scenes for missions 9 and 11 are absent from the stock archive and fall back to the operational map.
- Victory medals and the implemented pilot abilities are listed on the debriefing. Missile interceptions and
  some ability effects tied to special gear options remain incomplete.
- Tour of Duty saves faction points, regional front-line changes and unit transfer offers. A complete Tour
  playthrough with combat outcomes still needs coverage.
- B65 saves the port's keyboard and device settings in `hgcontrols.cfg` and named profiles in separate files.
  B64's Graphics Type offers "Software 640" and "Direct3D" (the original lists the
  system's devices). With the game's hgsnd.cfg saying software, missions start in the SOFTWARE look (Ctrl+L toggles).
- The list-zeroing flag (HGCAR +0x218) is set only by the original's typed cheat codes, which the port doesn't read.
- The briefing's gear above the game's level is drawn dark only for a game whose gear is above it (the lists keep to
  the level).

## Multiplayer

- LAN play over the port's own UDP transport: ANET2's wire format isn't traced, so the port can't play against the
  original, and only "LAN (UDP/IP)" is offered (no IPX, Internet lobby, modem or null modem).
- Generated multiplayer rounds bind the players to the stock EN00STAR through EN07STAR tags. Co-op uses USERSTAR.
  Earlier builds still use their roster-order teams when they join a mixed-version round. The port's host
  synchronizes objective progress, destroyed structures and contact-triggered mine detonations. Some special
  networked objective cases still need coverage. The in-mission scoreboard lists players and computer-controlled
  Gears in current sessions. Mixed-version sessions retain their player-only score exchange.
- The LAN lobby uses stock gear selections shared with the host at launch. Mixed-version sessions use the
  mission's default loadout. B49's password, encrypted chat, B60's channels and the death movies (state 0x4b)
  remain open. Mixed-version LAN matches use the earlier rules without regeneration.
  Lobby chat uses the port's own tags. Mission chat uses CH for public and direct messages. The sim's
  CO / SN / AI / DI / TC / CA messages remain open.
- Peers receive the gear’s stance, torso twist and tilt plus the aim point and missile lock used by remote weapon
  bursts. Spread, shot timing and lag compensation can still differ between peers.

## Sound

- With the voices' level at 0 the radio's text shows in the message bar for 0x712 ticks, as the original.
- Spoken-line .sfl files are looked for in the game folder's KEATING folder (a cd/ subfolder stands in for the CD
  root); neither disc has any.
- Many objectives name failure voices the archive doesn't have ("avon009F", "avom033F"); the original plays nothing
  for those, and neither does the port. "BET68" (out of time) isn't in the archive either.
- The hub animations are silent, as the original's.

## Ports and build

- The releases have FFmpeg built in for the movies (Indeo 5); a build of your own needs FFmpeg for them, otherwise
  they're skipped.
- Generated missions (Tour of Duty, multiplayer) are written into the game folder as RAN*.BWD / RAND*.BWD files, as
  the original does. Run simultaneous sessions from separate writable game folders.
