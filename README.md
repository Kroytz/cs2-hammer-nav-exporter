# CS2 Hammer Nav Exporter

Windows tooling that automates Hammer's **Nav Mesh Editing** preview workflow and
exports the generated navigation polygons to an unofficial JSON format.

The project accepts either an editable Source 2 `.vmap` or a Workshop/map `.vpk`.
For VPK input it can use ValveResourceFormat (VRF) to recover the VMap and its
world-node assets before launching Hammer. The original map and VPK are never
edited in place.

> [!WARNING]
> This is reverse-engineered, version-specific tooling. It injects a DLL into the
> Hammer `cs2.exe` process and calls internal functions from `hammer.dll` and
> `navsystem.dll`. A CS2 update can invalidate the verified addresses. The wrapper
> refuses unknown binary hashes unless `-AllowUnverifiedBuild` is supplied.

This project is not affiliated with or endorsed by Valve Corporation.

## Status

The current address set is verified for:

| Module | SHA-256 |
| --- | --- |
| `hammer.dll` | `58AAA74D4F435BB6D377BE357E6FC5DBCBEB1F36535B8DA2D73EA3C3115BCFF9` |
| `navsystem.dll` | `A2D67F23FB2A4606E81F7B0720717DED0E2E8694F6EF14B5E94D4E6C87B2F586` |

Validated cases include a seedless 129-area test map, a 1,086-area map, and
two-stage extraction of the Workshop package for `ze_ffxii_westersand_v8`.

## Requirements

- Windows 10 or 11, x64
- Counter-Strike 2 Workshop Tools with Hammer installed
- PowerShell 7 (`pwsh`)
- Visual Studio 2022 C++ Build Tools and CMake 3.24+ when building from source
- `Source2Viewer-CLI.exe` from
  [ValveResourceFormat releases](https://github.com/ValveResourceFormat/ValveResourceFormat/releases)
  when processing VPK input

Do not use the GUI-only `Source2Viewer.exe` for unattended VPK extraction. Place
the CLI executable and its shipped native DLLs in `tools\bin`, put the CLI at
`D:\Source2Viewer-CLI.exe`, or make `Source2Viewer-CLI.exe` available on `PATH`.

## Build

From a Visual Studio developer shell:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The PowerShell pipeline searches these locations for
`HammerNavInjector.exe` and `HammerNavAutomationV16.dll`:

1. `tools\bin`
2. `build\Release`
3. `build`
4. `out\build\Release`
5. `build-ninja`

## Quick start

Close all existing CS2 and Hammer processes first. The wrapper deliberately
refuses to attach when another `cs2.exe` is already running.

For a VMap:

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File .\tools\Invoke-HammerNavPipeline.ps1 `
  -VMapPath "E:\maps\example_d.vmap" `
  -AllowInjection
```

For a VPK:

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File .\tools\Invoke-VpkHammerNavPipeline.ps1 `
  -VpkPath "D:\workshop\example_dir.vpk" `
  -ExtractionDirectory "E:\decompiled-example" `
  -OutputDirectory "E:\nav-output" `
  -AllowInjection
```

You can also drag a `.vmap` or `.vpk` onto
`tools\Run-HammerNavPipeline.cmd` after building the project and installing the
optional VRF CLI dependency.

Use `-PlanOnly` to inspect all paths, dependency detection, and module hashes
without writing, launching Hammer, or injecting. Use `-ExtractOnly` with the VPK
wrapper to stop after VMap recovery.

## VPK workflow

The VPK wrapper:

1. Lists the outer archive without extracting it.
2. Selects a direct VMap or the largest matching non-skybox nested VPK.
3. Extracts nested VPKs through a temporary file isolated from unrelated
   `gameinfo.gi` files.
4. Loads CS2's real `game\csgo\gameinfo.gi` and decompiles the selected map with
   multiple worker threads.
5. Normalizes VRF's flat output into Hammer's expected
   `maps/<map>/worldnodes` and `maps/<map>/_vrf/physics_surfaces` layout.
6. Hands the normalized VMap to the Hammer pipeline.

Pass `-MapPattern "ze_example*"` when an archive contains multiple candidates.
`-FullVpkDecompile` processes the entire selected package and may consume much
more time and disk space.

## Output

The default output directory is `nav-output` next to the input VMap. Important
files are:

- `<map>.nav-preview.raw.json`: direct in-process preview extraction
- `<map>.nav.json`: repaired geometric adjacency, intended for consumers
- `<map>.nav.summary.json`: validation and connectivity statistics
- `<map>.generation.log`, `<map>.status.log`, `<map>.export.log`: diagnostics

Each exported area contains its ID, polygon index, flags, center, vertices, and
connections. The repair stage reconstructs reverse/geometric adjacency and checks
for invalid targets, non-finite coordinates, isolated areas, and connected
components.

The JSON format is intentionally unofficial. Stock CS2 does not load it directly;
a custom game-side loader is required. It does not currently preserve every
official `.nav` feature, including ladders, off-mesh links, places, and all
per-hull metadata.

With no walkable seed, the automation temporarily disables island removal so all
walkable islands remain in the preview. Consumers should filter components using
spawn reachability, area, or map-specific bounds.

## Project layout

```text
src/        Native injector, Hammer automation DLL, and JSON extractor
tests/      Synthetic memory-layout and JSON export test
tools/      End-to-end PowerShell and drag-and-drop entry points
tools/bin/  Local/release binaries and optional VRF CLI (not committed)
```

## Troubleshooting

- **Binary hash mismatch:** CS2 updated. Re-analyze and rebuild instead of blindly
  enabling `-AllowUnverifiedBuild`.
- **Existing `cs2.exe`:** close CS2/Hammer and retry; the tool will not choose an
  arbitrary existing process.
- **No VMap in a Workshop package:** supply `-MapPattern` when multiple nested map
  packages exist and inspect `source2viewer-cli.log`.
- **Missing material warnings:** legacy/custom material references may be absent
  even when geometry recovery succeeds. Review Hammer rendering and collision
  before trusting the result.
- **Antivirus warning:** remote-thread DLL loading is injector behavior and may be
  flagged. Build from source and review `src/injector.cpp` before use.

## Third-party software

ValveResourceFormat is a separate project and is not included in this repository.
Refer to its own license and release documentation. Counter-Strike, Source 2, and
Hammer are Valve trademarks.

## License

No license has been granted for this repository yet. Until the owner selects a
license, the default copyright restrictions apply.
