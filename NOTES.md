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

## Frame generation (checked in the source, 2026-12-10)
- Hokkaido's (and Eden's) renderer has frame generation in its Vulkan present path: src/video_core/renderer_vulkan/present/frame_gen.cpp and lsfg_*.cpp, src/video_core/frame_gen/lossless_dll.cpp.
  It is built when ENABLE_LSFG is ON (our Eden core builds with it OFF). Two types (settings_enums.h: FrameGenType Lsfg, Fsr3); FSR 3 Fluid Motion comes from externals/FidelityFX-SDK.
- LSFG needs the user's own Lossless.dll (from Lossless Scaling): the code validates it as a PE file, reads the shader resources out of it (ids listed in lossless_dll.h) and translates them to SPIR-V,
  cached in lsfg_spirv.cache. Nothing from Lossless Scaling is shipped; the user supplies the dll like keys and firmware.
- Settings (Switch settings.h): frame_gen (bool), frame_gen_type, frame_gen_multiplier, frame_gen_target_rate, frame_gen_flow_scale(_auto), frame_gen_queue_target.
- To do for the core: ENABLE_LSFG=ON, map ArmPlay options to those settings, point GetLosslessDllPath at the ArmPlay folder, and let retro_run output the extra frames with correct pacing (generated frames mean more than one video_cb per emulated frame).
- Only works inside emulators whose renderer we build (Eden and this core). PS3/PS4/Xbox would need a separate post-process in ArmPlay's own display path.
- Banana Native frame generation reuses the same LSFG port (its README, MIT licence, repo moved to git.eden-emu.dev/Wick3dPhant0m/BananaNative).
