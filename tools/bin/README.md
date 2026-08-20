# Runtime binaries

This directory is intentionally not populated in source control.

Release packages may place these project binaries here:

- `HammerNavAutomationV16.dll`
- `HammerNavInjector.exe`
- `HammerNavSignatureVerifier.exe`

For VPK input, the wrapper automatically downloads the latest official Windows
x64 CLI archive to the repository-level `s2v-cli` directory when no CLI is found.
You may instead copy `Source2Viewer-CLI.exe` and its shipped native DLLs here.

When running from a source checkout, the pipeline can use the project binaries
directly from a normal CMake `build` directory; they do not need to be copied here.
