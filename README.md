# CS2 Hammer Nav Exporter

Windows tooling that automates Hammer's **Nav Mesh Editing** preview workflow and
exports the generated mesh as a stock Source 2 `.nav` file. An unofficial JSON
representation remains available as an opt-in diagnostic/interchange format.

The project accepts either an editable Source 2 `.vmap` or a Workshop/map `.vpk`.
For VPK input it can use ValveResourceFormat (VRF) to recover the VMap and its
world-node assets before launching Hammer. The original map and VPK are never
edited in place.

> [!WARNING]
> This is reverse-engineered tooling. It injects a DLL into the Hammer `cs2.exe`
> process and uses internal layouts from `hammer.dll`, `navsystem.dll`, and
> `resourcecompiler.dll`. Exact verified hashes are preferred. When the profile
> uses `compatibility_mode=signatures`, an unknown build may proceed only if all
> required signatures resolve uniquely and every runtime layout check succeeds.

This project is not affiliated with or endorsed by Valve Corporation.

## Status

The current runtime profile is stored in `config\cs2-build.ini` and verified for:

| Module | SHA-256 |
| --- | --- |
| `hammer.dll` | `897CF4150CEE6F754AF9301EAFBA7BC0FC599F4AB2EEF9817BC30F0E2FFB80A7` |
| `navsystem.dll` | `147E2A91F995BE24664901B70C714A601A2FF291526EE8AD6E8D0A4E53587D77` |
| `resourcecompiler.dll` | `9848E93F1A9A71E0859D46874531AABEBBA640A60B89DE178EA073DC02E33D16` |

Validated cases include a seedless 129-area test map, automatic spawn seeding on
`zm_72jie_d` (717 retained areas versus 1,086 with the old keep-all fallback),
and two-stage extraction of the Workshop package for `ze_ffxii_westersand_v8`.
The outputs were independently parsed as NAV version 36 by Source 2 Viewer.

## Requirements

- Windows 10 or 11, x64
- Counter-Strike 2 Workshop Tools with Hammer installed
- PowerShell 7 (`pwsh`)
- Visual Studio 2022 C++ Build Tools and CMake 3.24+ when building from source
- Internet access on the first VPK run, or a manually installed
  `Source2Viewer-CLI.exe`

Do not use the GUI-only `Source2Viewer.exe` for unattended VPK extraction. When
the CLI is missing, the VPK wrapper queries the latest official
[ValveResourceFormat release](https://github.com/ValveResourceFormat/ValveResourceFormat/releases),
downloads the Windows x64 CLI ZIP, verifies GitHub's SHA-256 digest when the API
provides one, and installs it to `s2v-cli` at the repository root. Existing CLI
installs are never auto-updated. Use `-SkipSource2ViewerDownload` to require a
manual installation in `tools\bin`, `D:\Source2Viewer-CLI.exe`, or `PATH`.

## Build

From a Visual Studio developer shell:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The PowerShell pipeline searches these locations for `HammerNavInjector.exe`,
`HammerNavAutomationV16.dll`, and `HammerNavSignatureVerifier.exe`:

1. `tools\bin`
2. `build\Release`
3. `build`
4. `out\build\Release`
5. `build-ninja`

Runtime signatures and object layouts are not
compiled into these binaries. The default profile is `config\cs2-build.ini`;
pass `-ConfigPath` to test another profile. The active generation path clicks
Hammer's Qt controls and therefore no longer depends on volatile Hammer vtable
or `GenerateNavPolyclip` addresses. Before Hammer starts, the verifier maps the
relevant modules without executing their entry points and requires every
configured signature to resolve uniquely. The injected DLL repeats the checks
before accessing an internal address. See [config/README.md](config/README.md)
for the IDA-backed signature and layout validation procedure after a CS2 update.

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

Use `-PlanOnly` to inspect all paths, dependency detection, runtime profile, and module hashes
without writing, launching Hammer, or injecting. Use `-ExtractOnly` with the VPK
wrapper to stop after VMap recovery. Add `-ExportJson` to either pipeline when
the optional repaired JSON representation is also needed.

By default the pipeline preserves Hammer's island-removal settings and stages
temporary `point_nav_walkable` entities at every unique T/CT player spawn when
the map has no existing walkable seed. The source VMap is never modified. Add
one or more explicit seeds for teleport-separated stages:

```powershell
pwsh .\tools\Invoke-HammerNavPipeline.ps1 `
  -VMapPath "E:\maps\ze_example_d.vmap" `
  -WalkableSeed "1024 -512 64","8192 2048 128" `
  -AllowInjection
```

Use `-NoAutoWalkableSeeds` to rely only on existing and explicitly supplied
seeds. `-KeepAllIslands` restores the old seedless behavior and deliberately
disables island removal; it cannot be combined with `-WalkableSeed`.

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
6. Converts a Binary DMX staged VMap to KeyValues2 when temporary walkable seeds
   must be inserted.
7. Hands the seeded staged VMap to the Hammer pipeline.

Pass `-MapPattern "ze_example*"` when an archive contains multiple candidates.
`-FullVpkDecompile` processes the entire selected package and may consume much
more time and disk space.

## Output

The default output directory is `nav-output` next to the input VMap. Important
files are:

- `<map>.nav`: official Source 2 NAV written by the game's version-36 serializer
- `<map>.nav.summary.json`: run metadata, binary hashes, and NAV header validation
- `<map>.generation.log`, `<map>.status.log`, `<map>.export.log`: diagnostics

The native exporter passes Hammer's generated `CNavMesh` to the serializer in
`resourcecompiler.dll`, so the primary output preserves the engine's current NAV
layout instead of reimplementing it. The wrapper validates the `0xFEEDFACE`
header and supported version range before reporting success.

With `-ExportJson`, two additional files are produced:

- `<map>.nav-preview.raw.json`: direct in-process preview extraction
- `<map>.nav.json`: repaired geometric adjacency for custom consumers

Each JSON area contains its ID, polygon index, flags, center, vertices, and
connections. The repair stage reconstructs reverse/geometric adjacency and checks
for invalid targets, non-finite coordinates, isolated areas, and connected
components. This JSON is intentionally unofficial and stock CS2 does not load it
directly; it also does not preserve every official `.nav` feature.

Walkable seeds select geometry reachable by ground movement. On maps whose
playable stages are connected only by teleports, provide at least one explicit
seed per stage; spawn-derived seeds alone may not cover every destination.

## Project layout

```text
src/        Native injector, Hammer automation DLL, official writer bridge, and JSON extractor
tests/      Synthetic memory-layout, JSON export, and runtime-profile tests
tools/      End-to-end PowerShell and drag-and-drop entry points
tools/bin/  Local/release binaries and optional VRF CLI (not committed)
config/     Runtime addresses, layouts, hashes, and update instructions
s2v-cli/    Automatically downloaded VRF CLI installation (not committed)
```

## Troubleshooting

- **Binary hash mismatch:** in `signatures` mode the run continues with a warning,
  but unique signature and layout validation still fail closed. A signature miss,
  ambiguous match, changed preview layout, or failed NAV validation requires a
  profile update. Do not use `-AllowUnverifiedBuild` to bypass those failures.
- **Existing `cs2.exe`:** close CS2/Hammer and retry; the tool will not choose an
  arbitrary existing process.
- **No VMap in a Workshop package:** supply `-MapPattern` when multiple nested map
  packages exist and inspect `source2viewer-cli.log`.
- **Missing material warnings:** legacy/custom material references may be absent
  even when geometry recovery succeeds. Review Hammer rendering and collision
  before trusting the result.
- **No walkable seed candidates:** pass one or more `-WalkableSeed "x y z"`
  values. Use `-KeepAllIslands` only when retaining disconnected geometry is
  intentional.
- **Antivirus warning:** remote-thread DLL loading is injector behavior and may be
  flagged. Build from source and review `src/injector.cpp` before use.

## Third-party software

Powered by [Source 2 Viewer](https://s2v.app)
([ValveResourceFormat](https://github.com/ValveResourceFormat/ValveResourceFormat)).

ValveResourceFormat is downloaded separately under the MIT License and is not
part of this repository's source code. Its notice is preserved in
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) and copied into automatic CLI
installations. Counter-Strike, Source 2, and Hammer are Valve trademarks.

## License

No license has been granted for this repository yet. Until the owner selects a
license, the default copyright restrictions apply.
