# Notes (2026-12-10)

## What this is built from
- Hokkaido (https://github.com/pavelgajdo/Hokkaido, branch nx2): an Android app of Lichii (zortos293/Lichii nx2), a fork of Eglantine, which is a fork of Eden (Switch 1). GPL-3.0.
  Switch 2 support is Eden plus a large amount of Switch 2 system emulation (nx2 services, NVN2/Ampere GPU command handling, SM86 shader lowering to Eden's Maxwell compiler,
  dynarmic ARMv8.1-8.5 decoding). See its NX2_NOTES.md. So this core is built on Hokkaido's tree, not on stock Eden.
- Our Eden core's patches (armplay/apply_patch.py) apply to Hokkaido's tree unchanged (checked by a dry run, 10 of 10 edits found).
- Requirements upstream states: arm64, Android 13+, Vulkan 1.3. Tested by them on Exynos/Xclipse phones; Adreno reports exist. Needs a lot of RAM for the big games.

## Related projects
- Banana Native (runs a game's own ARM64 code natively instead of emulating; "Prepare" step builds a pack from your dump; per-game profiles) is a separate pipeline, also inside Hokkaido since 0.7.0.
- Frame generation: Lossless Scaling's Vulkan frame generation exists on Android as ports (LSFG-Android, GameNative); Eden's own CMake already has ENABLE_LSFG / ENABLE_RESHADE options.
