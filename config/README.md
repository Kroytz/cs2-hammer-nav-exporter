# Updating the CS2 runtime profile

`cs2-build.ini` is the only file that should contain CS2-build-specific virtual
addresses, object offsets, preview-layout offsets, and verified module hashes.
The native binaries load the layout at runtime; changing a profile does not
require recompilation unless the protocol or extraction logic itself changed.

Never copy values from an older build without verifying them. Keep the old file
until the new profile passes both a small synthetic map and a real map.

## 1. Record and verify the binaries

Hash these exact files and update `[Build]`:

```powershell
Get-FileHash -Algorithm SHA256 `
  "<cs2>\game\bin\win64\tools\hammer.dll", `
  "<cs2>\game\bin\win64\navsystem.dll", `
  "<cs2>\game\bin\win64\resourcecompiler.dll"
```

Open the same files in IDA. Record each database image base exactly as IDA shows
it. All configured addresses are IDA virtual addresses, not process addresses.
The loader derives an RVA from the configured VA and IDA base, then applies the
actual ASLR module base at runtime.

## 2. Recover the Hammer symbols

Use strings, RTTI, vtable xrefs, constructors, and call sites together. Do not
identify an address from a single byte pattern.

- `tool_vtable*_va`: locate RTTI and constructors/destructors for
  `CToolNavMeshPolyclip`. Confirm all five vtable pointers and their field offsets
  on the same live object. The object must also expose a readable current map
  document and UI pointer at the configured offsets.
- `ui_vtable*_va`: locate `CQToolNavMeshPolyclipUI` RTTI/constructors. Confirm the
  secondary vtable and the back-pointer to `CToolNavMeshPolyclip`.
- `generate_nav_polyclip_va`: start at the visible **Nav Preview** action/button,
  follow its callback, and identify the function that builds the preview mesh.
  Confirm it from callers and the resulting preview data, not from a guessed name.
- `tool_*`, `ui_*`, and `document_*` offsets: recover them from repeated member
  accesses in the constructors and Nav Preview callback. Validate the complete
  UI -> tool -> document -> owner/state chain in a live Hammer process.

Store VAs exactly as shown by IDA. Use IDA's address/RVA facilities or the MCP
integer-conversion tool when changing notation; do not hand-convert number bases.

## 3. Recover the NavSystem ConVars

Find the strings `nav_gen_island_removal` and
`nav_gen_island_removal_all_hulls`, then follow each xref to its registration
thunk. The first registration object/global is the configured registrar VA.

Confirm the standard Source 2 ConVar shape:

1. The thunk registers the exact name string.
2. The adjacent live pointer resolves to a writable ConVar instance at runtime.
3. The value byte is boolean and is located at `convar_value_offset` (currently
   `0x58`) or, for the fallback representation, directly at the pointer.

Use `HammerNavUiProbe --convars <pid> --config <ini>` to inspect the two resolved
runtime locations without changing them.

## 4. Recover the preview layout

Generate a known small Nav Preview and use the visible area count as the bounded
memory-scan anchor. A candidate header is valid only when:

- its configured count equals the UI count;
- its area-pointer array is readable;
- sampled areas contain their own expected index;
- polygon indices and centers are plausible;
- mesh, polygon-record, and vertex pointers resolve to finite geometry;
- connection targets resolve back into the same area-pointer set.

Recover every `[Preview]` offset from the code that reads/writes these structures
or from repeated live observations. Do not change only the header offsets while
leaving area, polygon, or connection offsets unverified.

## 5. Recover the official NAV writer

Search `resourcecompiler.dll` for the `SaveNavMeshToBuffer:` diagnostic and the
immediate NAV magic `0xFEEDFACE`. The writer must begin by writing the magic and
current file version, then serialize the same `CNavMesh` area count and pointer
array used by the preview extractor. Confirm its caller is the map NAV output
path rather than a debug-only mesh exporter.

Record the function's IDA VA as
`[ResourceCompiler] save_nav_mesh_to_buffer_va`. The current writer emits NAV
version 36 and depends on `tier0.dll`'s `CUtlBuffer` constructor,
`WriteToFile`, `DetachMemory`, and `MemAlloc_FreeFunc` exports. If any of those
exports or the writer signature changes, update the native bridge rather than
changing only the address.

## 6. Validation matrix

After updating a profile:

1. Run `-PlanOnly`; hashes and the selected profile must match.
2. Run the native CTest synthetic extractor test.
3. Generate the 129-area seedless test map, confirm exact area count, and parse
   the emitted `.nav` with the current Source 2 Viewer CLI.
4. Generate a larger known map and compare area count, finite vertices,
   connections, components, and isolated-area statistics with the previous build.
5. Verify failed runs restore both island-removal ConVars and the document
   nav-editing flag, and that Hammer can close normally.

Only after this matrix passes should the new hashes replace the old profile.
