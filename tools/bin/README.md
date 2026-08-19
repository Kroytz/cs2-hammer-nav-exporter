# Runtime binaries

This directory is intentionally not populated in source control.

Release packages may place these project binaries here:

- `HammerNavAutomationV16.dll`
- `HammerNavInjector.exe`

For VPK input, copy `Source2Viewer-CLI.exe` and the native DLLs shipped beside it
in the official ValveResourceFormat Windows CLI archive into this directory.

When running from a source checkout, the pipeline can use the project binaries
directly from a normal CMake `build` directory; they do not need to be copied here.
