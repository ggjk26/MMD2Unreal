# Unreal Engine 5.9 port (work in progress)

This branch targets **Unreal Engine 5.9 on Win64**. It preserves the original PMX/VMD importers, camera and character VMD exporters, IK Rig / Control Rig integrations, SDEF correction, and KawaiiPhysics dependency.

## Status and caveats

- The plugin descriptor now targets UE 5.9. This is **not** proof that the C++ modules build or that the binary assets open in UE 5.9.
- The tracked `Binaries/Win64/UnrealEditor-*.dll` and `UnrealEditor.modules` were produced for an older engine and **must not** be installed or distributed as UE 5.9 binaries. Build from source instead.
- The `Content/Manny` and `Content/Materials` assets require an actual UE 5.9 editor load check and may require an in-editor resave.
- The third-party **KawaiiPhysics** and its editor module `KawaiiPhysicsEd` must be available and compatible with UE 5.9. Optional VRM4U is not needed for the core PMX/VMD importer.
- UE 5.9 changes animation and skeletal-mesh workflows. Focus compile/error triage on `MMDPmxAssetImporter`, `MMDPmxIKRigFixup`, `MMDMannequinRetargetSetup`, `MMDControlRigBuilder`, `MMDPmxPostProcessBuilder`, SDEF and VMD exporters. Preserve the algorithms; do not disable a feature to silence a build error.

## Build using an installed UE 5.9 and Visual Studio C++ toolchain

From PowerShell, with an installed engine at `C:\Program Files\Epic Games\UE_5.9`:

```powershell
$UE = 'C:\Program Files\Epic Games\UE_5.9'
$Plugin = (Resolve-Path './MMD2Unreal.uplugin').Path
$Output = Join-Path (Get-Location) 'Dist/UE5.9/MMD2Unreal'
& "$UE\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin -Plugin="$Plugin" -Package="$Output" -TargetPlatforms=Win64 -Rocket
if ($LASTEXITCODE -ne 0) { throw "UE 5.9 BuildPlugin failed ($LASTEXITCODE)" }
```

Use a clean UE 5.9 project with the plugin source under `Plugins/MMD2Unreal` if you need plugin-to-plugin dependencies unavailable to the standalone `BuildPlugin` host. Copy or install a UE 5.9-compatible KawaiiPhysics into the project or engine plugins first; enable the plugin and rebuild both C++ modules. Do not copy the tracked UE 5.8 DLLs into the new installation.

## Smoke test after successful compilation

1. Import a PMX 2.0 model with Japanese names, textures, vertex and group morphs, and SDEF; verify skeletal mesh, skeleton, material instances, and morph targets.
2. Confirm `ABP_Post_*`, IK Rig, bidirectional `RTG_*`, `CR_*`, `CRMMD_*` compile, can be saved/reopened, and reproduce MMD bones and expressions.
3. Test CCD IK, Grant, arm anti-clipping and KawaiiPhysics for hair/skirt chains; verify there is no crash on loading or reimport.
4. Import and export both VMD animation and VMD camera. Verify the 30/60 FPS and Bezier interpolation paths.
5. Reimport the PMX with selective overwrite flags and confirm unselected assets survive unchanged.

**Completion criteria:** two C++ modules build in UE 5.9, the editor starts with the plugin enabled, imported assets survive an editor restart, and the listed regression tests pass. Until those checks run, classify this branch as a port-in-progress rather than a working UE 5.9 release.
