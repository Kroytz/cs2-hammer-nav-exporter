# Updating the CS2 runtime profile

Current profile: **CS2 build 26445667, audited 2026-11-06**. The exact installed
binaries were checked statically and the offline tests pass. Live Hammer
generation/export is still pending; see [the audit record](updates/2026-11-06.md).

Every key in `cs2-build.ini` has a machine-checkable, per-key recovery record in
`recipes/*.yaml`. Start with [RECOVERY.md](RECOVERY.md) for the repeatable IDA
and live-process workflow ([中文](RECOVERY_ZH.md)). The `config_recipe_coverage` test rejects missing,
extra, duplicate, or stale recipe values.

`cs2-build.ini` contains the audited module hashes, runtime signatures, and
object/preview layout offsets. The native binaries
load this data at runtime; ordinary profile changes do not require recompilation.

The default `compatibility_mode=signatures` policy behaves as follows:

- exact hashes identify the audited binaries; the audit record defines which
  static and live checks have actually passed;
- hash mismatches produce a warning rather than an automatic bypass;
- every required signature must resolve exactly once in an executable PE
  section;
- RIP-relative results must resolve inside the same loaded module;
- document, preview, geometry, connection, writer, and NAV-header validation
  continue to fail closed.

Set `compatibility_mode=strict` when a deployment must reject every unknown hash.
`-AllowUnverifiedBuild` only overrides the wrapper's hash policy; it does not
disable native signature or layout validation.

Never replace a signature with a short guessed byte sequence. Keep the previous
profile in Git, record pending live checks explicitly, and do not label a static
update as fully runtime-verified until both a small map and a real map pass.

## 1. Record the binaries

Hash these exact files and record both the results and the completed portion of
the validation matrix when updating `[Build]`:

```powershell
Get-FileHash -Algorithm SHA256 `
  "<cs2>\game\bin\win64\tools\hammer.dll", `
  "<cs2>\game\bin\win64\navsystem.dll", `
  "<cs2>\game\bin\win64\resourcecompiler.dll"
```

Open the same files in IDA and compare each configured signature against both the
previous and candidate build. Addresses shown in logs are derived results and do
not belong in the profile.

## 2. Hammer layout

Generation is dispatched through the visible **Navigation** and **Nav Preview**
Qt controls. The active path no longer calls `GenerateNavPolyclip` directly and
does not use `CToolNavMeshPolyclip` or `CQToolNavMeshPolyclipUI` vtable addresses.
Do not reintroduce those volatile addresses unless the UI path is deliberately
replaced.

The remaining `[Hammer]` values describe the
`CQToolNavMeshPolyclipUI -> CToolNavMeshPolyclip -> current document -> owner/state`
chain. Recover them from repeated constructor/member accesses and validate the
complete chain in a live Hammer process. The nav-editing flag must resolve to a
writable boolean and must be restored after both success and failure.

## 3. NavSystem ConVar signatures

Find `nav_gen_island_removal` and `nav_gen_island_removal_all_hulls`, follow each
registration/use xref, and confirm the actual ConVar value access in that build:

1. the thunk registers the exact name string;
2. the use site loads the adjacent live instance pointer (build 26445667 reads
   the value directly at instance + `0x58`);
3. the signature begins at `mov rax,[rip+disp32]` for that live-pointer load;
4. the referenced instance field matches `convar_value_offset` (currently
   `0x58`); finding a readable boolean at another address is insufficient.

`*_address_mode=rip_relative32`, `*_displacement_offset=3`, and
`*_instruction_end_offset=7` describe that instruction encoding. Patterns must
include enough following control-flow bytes to distinguish the two ConVars and
must produce one match in the candidate binary. Recheck older builds only if
the updated profile is intended to support them; compatibility is not implied.

`HammerNavUiProbe --convars` reads the remote module and resolves the same
signatures without changing the ConVars.

## 4. Preview layout

Generate a known small Nav Preview and use the visible area count as the bounded
memory-scan anchor. A candidate header is valid only when:

- its configured count equals the UI count;
- its area-pointer array is readable;
- sampled areas contain their own expected index;
- polygon indices and centers are plausible;
- mesh, polygon-record, and vertex pointers resolve to finite geometry;
- connection targets resolve back into the same area-pointer set.

Recover every `[Preview]` offset from code that reads/writes these structures or
from repeated live observations. Do not update one header offset while leaving
area, polygon, and connection layouts unverified.

## 5. Official NAV writer signature

Search `resourcecompiler.dll` for `SaveNavMeshToBuffer:` and the immediate NAV
magic `0xFEEDFACE`. Confirm the function writes the current version and serializes
the same `CNavMesh` used by the preview extractor.

Create a relocatable signature from the function prologue and verify it has one
match in both builds. `save_nav_mesh_to_buffer_address_mode=match` resolves the
pattern start as the callable address. Production export requires the unique
signature and does not accept a configured absolute/RVA fallback.

The current writer emits NAV version 36 and depends on these `tier0.dll` exports:

- `CUtlBuffer::CUtlBuffer`
- `CUtlBuffer::WriteToFile`
- `CUtlBuffer::DetachMemory`
- `MemAlloc_FreeFunc`

If an export, call signature, or NAV version changes, update the native bridge
rather than only changing the byte pattern.

## 6. Validation matrix

After updating a profile or signature scanner:

1. Run `-PlanOnly`; confirm the selected profile, compatibility mode, hashes, and
   `hashes_match` state.
2. Build and run all CTest targets, including ambiguous-signature fail-closed and
   RIP-relative-resolution tests.
3. Generate the 129-area test map and parse the emitted `.nav` with the current
   Source 2 Viewer CLI.
4. Generate a larger known map and compare area count, finite vertices,
   connections, components, and isolated-area statistics with the prior build.
5. Exercise `-KeepAllIslands` so both NavSystem signatures and writable ConVar
   storage are validated.
6. Verify successful and failed runs restore both ConVars and the document
   nav-editing flag, and that Hammer closes normally.
7. For compatibility-mode testing, temporarily substitute a non-matching expected
   hash and confirm the wrapper warns while native signatures still resolve; then
   corrupt or duplicate a test signature and confirm execution fails closed.

Until the matrix passes, the hashes identify a statically audited profile with
live validation pending, not a fully runtime-verified profile.
