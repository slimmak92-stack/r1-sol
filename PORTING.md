# Porting notes: sols-asi-main -> chabar.asi

Addresses, signatures and offsets were copied from the SOLS.asi source (file named in each code comment). Licence: SOLS.asi's LICENSE
says reuse of its code needs SOLS's written permission. Make sure you have that for what is ported.

## In this build (from SOLS.asi)
StockGuards, AddonFix, ChatLogs, ClientFixes, CodsmpGuard, EarlyPatches, FpsFixes, LightPools, RemoveCap, SampDamageFix, Watchdog,
ReloadRing, Dirt (own rewrite), Labels (AFK glyph + typing marker). BulletTraces is a port of VC-IIIBulletTraces 1.0, not of SOLS.

## Removed
AlphaFix (made tree edges look speckled in game), Space (analysis half only, plays no sound), EmptyGun (needed CPed/CWeapon offsets
that are in no zip), GameTweaks, Backstab, DriverFire, Unbreakable, LeanBoost (gameplay changes, all off by default).

## Still needs values to do anything
ClientFixes' fade-model guard (>152 materials) stays idle until the three `[clientfixes]` layout values are set (see README).
