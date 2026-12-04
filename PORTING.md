# Porting inventory: sols-asi-main -> sols-healthbar-main (chabar.asi)

Source of truth: the two zips you gave me. Every address, byte signature and offset in the new code was copied from the SOLS.asi source
(file named in the code comment). Nothing was compiled or run in-game here.
Licence: SOLS.asi's LICENSE says reuse of its code needs SOLS's written permission. Make sure you have that for what is ported.

## Ported in this pass (new files in src/)
| Module | From SOLS.asi | Default | Notes |
|---|---|---|---|
| StockGuards | Main.cpp: scripted-task slots, ped col model, ped hit col, fx emitter texture, anim nodes | on | 5 crash guards, each signature-checked |
| AddonFix | AddonFix.h + Main.cpp EnsureAddonSyncFix | on | samp.dll 0.3.DL R1 only (PE timestamp checked), polled every 2 s from the monitor thread |
| GameTweaks | Main.cpp: city drag, swim cap, camera/big objects | off | SwimCapStep 0.15 is SOLS's value, uncalibrated |
| Backstab | Backstab.cpp | off | blocks your knife stealth kill |
| DriverFire | DriverFire.cpp | off | blocks the driver's own drive-by shots |
| Unbreakable | Unbreakable.cpp | off | model list from ini (SOLS's 17968 is its own map); live objects fixed via the raw pool layout |
| EmptyGun | EmptyGun.cpp | off | CPed/CWeapon offsets are NOT in your zips: `[emptygun]` has no defaults and the module refuses to install until all 11 are set |
| GameSites.h, IniParse.h | helpers | | IniParse is checked natively by tools/iniparse_selftest.cpp |

## Already in your tree (same logic as SOLS.asi, nothing to do)
AlphaFix(+Core), ChatLogs, ClientFixes, CodsmpGuard, EarlyPatches, FpsFixes, LeanBoost, LightPools, RemoveCap, SampDamageFix, Watchdog, FileW,
ReloadRing (core/ReloadRing.inl), Dirt (your own rewrite), Labels (AFK glyph + typing marker only).

## Portable, not ported yet
- Overlay: radar/map draw-call hooks. Raw addresses, easy, but nothing in your tree draws on the radar yet.
- Minimap: HD radar tile swap. Needs TxdDef/RwTexture/RwRaster layouts (plugin-sdk, not in your zips).
- Labels tag_occlude (+TagOccludeCore.h): needs map-object matrix/collision layouts (plugin-sdk).
- Compat/CompatCore: more crash guards (frame-name length, missing animation, missing collision, model table sync, sampfix ini-reader) and a mod-conflict watch. Large, uses plugin-sdk anim/model structs.
- ModelEvict + Health streaming budget: address-space saving. Health's LAA step edits gta_sa.exe on disk, so not ported without your say-so.
- HitchCore.h: pure hitch formatter, only useful together with Health's load timing.

## Not portable (need the SOLS server, its loader or its custom content)
- Server-op driven: Click, Hint, UiTex, Occluders, Downed, MeleeSync, OwnBubble, WalkStyle, CmdHints, Gps, Radar, PolyZone, PreviewSpin, NetPeds, Rows, PaintParts, Flags, DevLog, MapIpl, MapSvc, Health reporting
- Anticheat / trust: FairPlay(+Params, StockHandling), EspGuard(+Core), ServerTrust, trust_anchors, trust_parse
- Updater / loader / reporting: BootLoader, loader_abi, Relaunch, ReleaseSig, StartupUpdate, ModelFetch, ArtCache, CrashReport, Splash, instance.h, modpath.h
- SOLS gun/animation/sound core: Core.cpp + core/*.inl, CarGun, GangArt.inl, acoustics/*, anim_embed.h, Main.cpp core-extension hooks (bullet test, vehicle damage, fx particle, ped task passes, sirens, vehicle look seeds)

## Before you build
- `cmake -B build -A Win32 && cmake --build build --config Release`
- Native check of the parsers: `g++ -std=c++20 -I src tools/iniparse_selftest.cpp -o t && ./t` (passed here)
- The six modules + AddonFix were syntax-checked here only against hand-written Win32/safetyhook stubs with g++; MSVC has not seen them.

## Update pass 2: newer SOLS.asi source (sols-asi-main-source.zip)
Compared every shared file. Differences in AddonFix, AlphaFix, Backstab, ChatLogs, CodsmpGuard, DriverFire, EarlyPatches, EmptyGun, FpsFixes, LeanBoost, LightPools, RemoveCap, Unbreakable, Labels (typing/AFK part) and the spike_abi helpers are plugin-sdk includes, SOLS server-trust gating or SOLS flags only; the logic and every address/signature you already have match. Nothing to change there. StockGuards, GameTweaks and EarlyPatches signatures were checked byte-for-byte against SOLS Main.cpp: all present and equal.

New and ported into ClientFixes (addresses, signatures and logic copied from SOLS ClientFixes.cpp; samp offsets are the 0.3.DL ones, checked by byte signature before any hook):
| Guard | Where | Needs |
|---|---|---|
| samp model file reader cut | samp.dll+0xBDA10 (SampChunkCore.h copied from SOLS) | nothing extra |
| samp object text after failed D3D Reset | samp.dll+0xA9AD0 | nothing extra |
| dynamic vertex buffer create | gta_sa 0x7F5A00 | nothing extra |
| fade model >152 materials | gta_sa 0x732480 | 3 ini values, see README `[clientfixes]` |
Not ported: Labels tag occlusion, Dirt (yours is a separate rewrite), Compat, StreamGuard, TexCopy, Preload, DnsFallback (SOLS server host), BarEase, BirthFade, CarGun and the rest of the list above (server-driven or plugin-sdk structs not in the zips).

Recipe for the three fade-guard values: in IDA/ReClass open 0x732480 (CVisibilityPlugins::RenderAtomicWithAlpha) and look at what it writes to the geometry before calling 0x7491C0: the dword it ORs a bit into is RpGeometry::flags (give its offset and the bit number), and the byte it clamps per material is the alpha of RpMaterial::color (give its offset inside RpMaterial). Models of 152 materials or fewer always go to SA's own code unchanged.
