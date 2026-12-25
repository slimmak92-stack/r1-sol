# chabar.asi

Optimized C++ `.asi` port of `chabar.lua` for GTA San Andreas / SA-MP (`0.3.7-R1` & `0.3.7-R3-1`).

## Building on GitHub Actions
1. Extract this ZIP and push its contents to the root of a GitHub repository.
2. Open the **Actions** tab in your repository and select **Build chabar.asi (x86)**.
3. Download the compiled `chabar.asi` from the workflow **Artifacts** (`chabar-asi-x86`).
4. Place `chabar.asi` in your GTA San Andreas root folder (requires an ASI loader).

## Local Build (Visual Studio / CMake)
```bat
cmake -B build -A Win32
cmake --build build --config Release
```

## Modules (src/)
- `main.cpp` – ring-style (bullseye) health/armour bar, drain trail, typing bubble, nametag font shrink
- `EarlyPatches` – pool/cache enlargements, video-mode fix, load guards
- `FpsFixes` – frame-rate dependent fixes (doors, swimming, siren/horn, etc.)
- `SampDamageFix` – keeps EBX in samp's ComputeDamageResponse hook (R1)
- `Dirt` – rebuilds blank vehicle grime textures from vehicle.txd and renders each car's own dirt level (SilentPatch is not needed: its vehicle-dirt fix is ported in, `[dirt] RemapFix=1`). Cars with a driver also get dirtier by the distance they drive (`DriveBuildup`, `MetresPerLevel`; the default is uncalibrated). Math is in `DirtMath.h`, checked by `tools/dirtmath_selftest.cpp`. If `vehiclegrunge256` in vehicle.txd is solid white (no dirt), a built-in tileable dirt pattern (`DirtGrunge.h`, checked by `tools/dirtgrunge_selftest.cpp`) is used instead
- `LightPools` – lamp light pools also fall on large static objects
- `Crosshair` – custom crosshair drawn on the aim point (EndScene hook). Five styles (cross, dot, circle, cross + dot, T), outline, colours, opacity; the gap can widen with movement speed and kick out when you fire. The stock aim crosshair is hidden by a signature-checked 6-byte patch at 0x58E21E (`HideStock=1`; gta_sa.exe 1.0 US). `[crosshair]` in the ini
- `ScreenFx` – CRT scanlines + film grain overlay ported from ManhuntHUD (FX.cpp), drawn over the finished frame from the EndScene hook. The grain uses ManhuntHUD's own 64x64 noise texture, embedded in `ScreenFx.cpp` (no txd needed). `[screenfx]` in the ini
- `ReloadRing` – own implementation: a progress ring on the crosshair while reloading (EndScene hook). Reload length is learned per weapon and the fill is eased; the ring simply disappears when the reload ends. All edges are anti-aliased. Look and colours are set in `[reloadring]`
- `Labels` – hooks samp's 3D-label text draw: `{FAFA01}` in a nametag draws samp's hourglass (AFK) glyph, `{FAFA02}` marks the player as typing (chabar draws its own bubble). Needs 0.3DL R1 offsets, signature-checked
- `RemoveCap` – raises samp's RemoveBuilding list from 1000 to 8192 entries (ported from SOLS.asi). samp 0.3.DL R1 offsets only; code bytes and image size are checked first, otherwise it stays out of the way
- `CodsmpGuard` – finds other ASIs' unhook-call-rehook `CreateFileA` hooks (the codsmp pattern) and routes them through one gate so two threads cannot corrupt each other's patch
- `Watchdog` – logs a stack snapshot to `chabar.log` when the game loop stops for 10 s while the game is in front and in-game. Its heartbeat is the EndScene hook
- `ChatLogs` – copies `SAMP\chatlog.txt` to `SAMP\sols-chatlogs\chatlog_<start time>.txt` every 2 s, one file per game session (off by default)
- `ClientFixes` – guards against three stock crashes (a road sign that cannot be built, a ped with no animation in `PlayFootSteps`, samp's vehicle model count on private model slots), stops map occluders hiding peds (`PedOcclusion`), and optionally hides samp's spawn selection buttons (`HideClassButtons`, off by default). Four more guards from the newer SOLS.asi: a fading model with more than 152 materials (needs three layout values in `[clientfixes]`, see below), samp's model-file reader on a downloaded file cut short, samp's object text after a failed D3D Reset, and the dynamic vertex buffer list after a failed create or Reset. Each is signature-checked and logs `clientfixes:` lines
- `LightPools` also: lamp lights with oversized custom pools are toned down to stock brightness, and optional car headlight pools (`[lightpools] CarHeadlights=1`)
- `EarlyPatches` also: the close-request logger now hooks further into the window procedure so it coexists with overlays that hook its entry
- typing bubble bitmap is embedded in `main.cpp`
- `StockGuards` – crash guards for stock-game faults, ported from SOLS.asi: all 128 scripted-task records busy, a ped model with a data-less collision model, a ped hit-collision model with missing spheres, an effect emitter without a texture, a ped with no animation nodes. Each is signature-checked (GTA SA 1.0 US) and switchable under `[stockguards]`
- `AddonFix` – samp.dll 0.3.DL R1 only: corrects the return address another mod's hook of samp's empty-car check stores (a crash when someone leaves a car near you). Watched from the monitor thread until the check is hooked
- `BulletTraces` – Vice City smoke trails behind bullets, a raw-address port of VC-IIIBulletTraces 1.0 (no plugin-sdk, no RenderWare calls). Replaces `CBulletTraces::AddTrace` (0x726AF0 and 0x723750) and draws after the call at 0x726AD0, exactly the points the original plugin patches; same per-weapon life/visibility, pool logic and growing/fading prism. The prism is drawn through the game's D3D9 device in one indexed draw; every state it touches (render, stage 0, sampler 0, FVF/declaration, shaders, stream 0, indices, world matrix) is saved and restored. The smoke texture is read from `models\VCBulletTrails.txd` if it exists, otherwise from a copy embedded in the ASI (`VCSmokeTexture.h`), so the TXD is optional. Own shots are skipped in first-person/sniper/rocket cameras while you stand still. Signature-checked: if 0x726AD0 is not a call into the exe, the stock traces stay. Faults switch it off for the session. `[bullettraces]` in the ini
- `SilentFixes` – byte patches ported from SilentPatch for SA (MIT, CookiePLMonster), GTA SA 1.0 US addresses. Each one checks the original bytes first and logs a `silentfixes:` line, so a limit adjuster or other mod that changed the same code is left alone. `StreamLists` raises the streamed entity linked lists 12000 -> 15000 (only if still stock); `RhinoLights` gives the Rhino working lights; `SkipSplash` skips the intro splashes (bytes checked on a real 1.0 US exe); `DesktopRefreshRate` uses the desktop refresh rate instead of 60 Hz (not with Framerate Vigilante); `RotorAlpha` draws blurred heli rotors and plane propellers with proper alpha (RenderWare states are set through the engine table at 0xC97B24, +0x20 set / +0x24 get); `SkinPipeline` keeps skinned objects (parachute) off the building day/night pipeline; `CdStreamFix` fixes the streaming data race (lock + condition variable, semaphore fallback; follows the jmp HOODLUM exes put on CdStreamSync; skipped if streaming already started or any byte differs); `ShadowAlpha` draws static and stored shadows with the alpha test off; `DirectionalFromSun` (off by default) lights from the timecycle sun vector. `[silentfixes]` in the ini
- `GameSites.h` / `IniParse.h` – shared address helpers and pure ini parsers (`tools/iniparse_selftest.cpp` checks the parsers natively)
- `spike_abi.h` / `gta_min.h` – `SafeRead` / `SafeCopy` helpers and the few GTA SA 1.0 US structs used

No plugin-sdk needed. MinHook and SafetyHook are fetched by CMake.

## Typing bubble
Exported `Chabar_MarkTyping(x, y, z)` (`__stdcall`, plain name): call about every 0.2 s per typing player; a mark lasts `kBubbleHoldSec`.

## chabar.ini (next to chabar.asi, optional)
```ini
[modules]
EarlyPatches=1
FpsFixes=1
SampDamageFix=1
LightPools=1
ReloadRing=1
Crosshair=1
ScreenFx=1
BulletTraces=1
Dirt=1
Labels=1
RemoveCap=1
CodsmpGuard=1
Watchdog=1
ChatLogs=0
ClientFixes=1
StockGuards=1
AddonFix=1
[clientfixes]
PedOcclusion=1
HideClassButtons=0
; no defaults on purpose (not in the SOLS or chabar sources): offset of RpGeometry::flags, offset of the alpha byte inside RpMaterial,
; bit number of rpGEOMETRYMODULATEMATERIALCOLOR. The >152-material fade guard stays uninstalled until all three are set. Decimal or 0x hex.
AlphaGeoFlagsAt=
AlphaMatAlphaAt=
AlphaModulateBit=
[lightpools]
CarHeadlights=0
[labels]
HideTyping=0
[dirt]
RemapFix=1
Rate=1.0
RemoteCars=1
DriveBuildup=1
MetresPerLevel=400
[fpsfixes]
DisableSiren=1
SkipGroups=
[bar]
OffsetX=0
OffsetY=0
[stockguards]
TaskSlots=1
PedCollision=1
HitColModels=1
FxTexture=1
AnimNodes=1
[crosshair]
; all optional. Sizes are pixels at 1080p. Colours are RRGGBB hex.
; Style: 0 cross, 1 dot, 2 circle, 3 cross + dot, 4 T (no top arm)
Style=0
; Mode: 0 only while aiming, 1 always (screen centre when not aiming)
Mode=0
; HideStock=1 hides the stock aim crosshair (only written if the exe bytes match)
HideStock=1
; GunsOnly=1 hides ours with fists, melee and thrown weapons (ignored while the stock one is hidden)
GunsOnly=1
Length=7
Thickness=2
Gap=4
Outline=1
DotSize=2
Radius=9
Opacity=100
Color=FFFFFF
OutlineColor=000000
; colour while firing (defaults to Color)
FireColor=FFFFFF
; extra gap in px at sprint speed, also used for the fire kick. 0 = fixed crosshair
Dynamic=6
[reloadring]
; all optional. Sizes are pixels at 1080p (scaled with the screen height). Colours are RRGGBB hex.
; Scale multiplies Radius/Thickness/Outline: 1 = default (~36 px across at 1080p), 1.5 = ~54 px, 2 = ~72 px
Scale=1
Radius=14
Thickness=3
Outline=1
Opacity=100
FillColor=FFFFFF
; set FillColorEnd to blend the fill from FillColor to this colour around the ring (e.g. FF3030 -> 40FF60)
FillColorEnd=FFFFFF
TrackColor=464646
Smooth=1
; edge crispness: PixelSnap=1 snaps size/position to whole pixels; EdgeSoftness is the anti-aliasing ramp width
; in px (0 = hard edges, default 1.25). The outline is a soft dark halo.
PixelSnap=0
EdgeSoftness=1.25
[bullettraces]
; Count = trace pool size, 1..256 (16 is cheaper). Thickness = radius (m) the trail spreads to over its life.
; Txd = optional VCBulletTrails.txd (game-folder relative); the embedded copy is used when it is missing
Count=256
Thickness=1.0
Txd=models\VCBulletTrails.txd
[screenfx]
CRT=1
CRTStrength=100
FilmGrain=1
GrainStrength=25
[bubble]
OffsetX=0
OffsetY=0
ShowAll=0
[debug]
TestDraw=0
```
Crashes are written to `chabar.log` as `CRASHLOG:` lines.

## Recoil + LowGfx (added)

```ini
[modules]
Recoil=1
LowGfx=1

[recoil]
Enabled=1
Strength=100       ; % of the base kick
StillScale=80      ; % kick while standing still
PitchSign=1        ; -1 if the kick goes the wrong way (down instead of up)
DriverBoost=1      ; stronger kick when shooting from the driver seat

[lowgfx]
GrassOff=0
LodMeters=0        ; 0 = follow menu
LodCapPercent=0    ; 0 = no cap, else 50-100
GrassSite=         ; hex address of the grass `jz near` (0F 84 30 03 00 00) -- nothing happens until set
LodScaleAddr=      ; hex address of the float LOD scale
```

## SilentFixes (added)

All SilentFixes patches run early (right after EarlyPatches, before the game starts), not from the late stage that waits for samp.dll and the D3D device. `SkipSplash`, `DesktopRefreshRate` and `CdStreamFix` are off by default / need that. `SkipSplash=0` and `DesktopRefreshRate=0` and `DirectionalFromSun=0` are OFF by default: set them to 1 in `[silentfixes]` to use them.

```ini
[modules]
SilentFixes=1

[silentfixes]
StreamLists=1          ; 12000 -> 15000 streamed entity list size
RhinoLights=1          ; Rhino lights work
SkipSplash=0           ; skip intro splashes
DesktopRefreshRate=0   ; desktop Hz instead of 60 Hz (restart game)
RotorAlpha=1           ; heli rotor / plane propeller alpha
SkinPipeline=1         ; parachute etc. skip the building pipeline
CdStreamFix=1          ; streaming thread data race
ShadowAlpha=1          ; static/stored shadows without alpha test
DirectionalFromSun=0   ; directional light from the sun vector
```
Vehicle dirt fix of SilentPatch was already in `Dirt` (`RemapFix=1`). Not ported: moon phases (needs PNG/RenderWare image calls), weapon rendering, detached car component colours, scaling fixes.

## TagOnPlayer (added, from dmitriyewich/tagOnPlayer)

Own nametag and bars, own chat bubble, bubble stack, command bubbles, RC and line-of-sight checks.
Settings are in `tagOnPlayer.ini` next to `chabar.asi` (made on first run). Every key is explained in `src/tag/README.md`.
For bubble stack set `StackChatBubbles=1`. For command bubbles fill `[OverlayCommands]`.
Turn all of it off with `[modules] TagOnPlayer=0` in `chabar.ini`. Remove `tagOnPlayer.asi` if you have it.
