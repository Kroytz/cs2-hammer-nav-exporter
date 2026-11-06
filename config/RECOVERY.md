# Reproducing every runtime-profile value

[中文说明](RECOVERY_ZH.md)

Latest audit and its actual verification scope: [2026-11-06](updates/2026-11-06.md).

The files under `recipes/` are the audit trail for `cs2-build.ini`. Each YAML
record is keyed by the exact `Section.key` name and contains the recorded value,
the anchor used to rediscover it, the recovery procedure, accepted evidence, and
runtime checks. This follows the useful part of a per-symbol reference workflow:
the result is not trusted without enough evidence for another analyst to repeat
the search on a clean database.

`tests/config_recipe_coverage_tests.ps1` deliberately parses only the stable
`Section.key` and `ini_value` lines. This keeps the records ordinary readable
YAML while making coverage and value drift testable without a YAML dependency.

## Required tools and inputs

- IDA Pro with Hex-Rays (or equivalent disassembler) for the exact current
  `hammer.dll`, `navsystem.dll`, and `resourcecompiler.dll`.
- A previous known-good build for cross-build comparison.
- Hammer running a small deterministic VMAP whose completed Nav Preview area
  count is known. Keep the 129-area fixture as the primary live-layout sample.
- A second, larger map for rejecting layouts that only happen to fit one sample.
- A debugger or memory viewer when a recipe calls for a live observation.

Always hash the binaries before analysis. Do not transplant an RVA, virtual
address, or instruction displacement from another build.

## Static recovery procedure

1. Load the current module at its normal image base and let IDA complete analysis.
2. Start from the recipe's string, RTTI, imported function, or immediate anchor.
3. Follow the documented xrefs to the semantic function; do not select a nearby
   function merely because its prologue is similar.
4. Recover member offsets from the actual memory operands. Require the same
   object chain or field to appear in the independent functions named by the
   recipe when multiple evidence sites are listed.
5. For a byte signature, wildcard relocation bytes, relative call targets,
   absolute addresses, and compiler-generated stack displacements. Keep stable
   opcode/control-flow bytes until the match is unique in executable sections.
6. Run the signature verifier against the exact files:

   ```powershell
   .\build\Release\HammerNavSignatureVerifier.exe `
     .\config\cs2-build.ini `
     '<cs2>\game\bin\win64\navsystem.dll' `
     '<cs2>\game\bin\win64\resourcecompiler.dll'
   ```

7. Compare the semantic function and the generated pattern with the previous
   build. A match in two builds is supporting evidence, not a substitute for the
   current-build semantic check.

## Live layout recovery procedure

Preview records are intentionally recovered as a coupled graph, not as isolated
integers. Generate the known preview, record its UI area count, and locate the
header candidate by that 32-bit value in committed writable memory. A candidate
is accepted only if all of these hold:

- its area-pointer array is readable and contains the UI count of non-null
  pointers;
- sampled areas store their own zero-based array index;
- polygon indices are `-1` or bounded non-negative indices and centers are finite;
- each indexed polygon has three or four valid vertex indices and finite world
  coordinates;
- connection targets point back into the same area-pointer set and target-edge
  values are bounded by the target polygon;
- the same layout passes the 129-area map and a larger unrelated map.

Use a one-field-at-a-time differential observation only to identify candidates.
The graph invariants above are the acceptance test. Never update one preview
offset without rerunning all preview validations.

## Updating a record

1. Copy the prior YAML entry and retain its semantic anchors.
2. Replace `ini_value`, current-build evidence addresses, and instruction excerpts.
3. Record at least one static or live derivation and every acceptance check.
4. Update `cs2-build.ini` only after the recipe is complete.
5. Run CTest. `config_recipe_coverage` must report the same number of INI keys and
   recipes; runtime-config and signature tests must also pass.
6. Record the audit scope with new module hashes. Complete the full validation
   matrix in `config/README.md` before describing them as runtime-verified.

## Recipe index

| File | Keys covered | Primary evidence |
| --- | ---: | --- |
| `recipes/build.yaml` | 5 | exact binary hashes and policy |
| `recipes/resourcecompiler.yaml` | 5 | NAV magic, diagnostic string, writer prologue |
| `recipes/hammer.yaml` | 6 | nav-tool RTTI and repeated document-chain accesses |
| `recipes/navsystem.yaml` | 11 | ConVar names, registration/use xrefs, RIP load |
| `recipes/qt.yaml` | 3 | Qt object traversal and QListData invariants |
| `recipes/preview.yaml` | 19 | live header/area/mesh/connection graph invariants |

Confidence describes the strength of the layout/semantic evidence, not which
tests have been run. Read the dated audit record for completed versus pending
live validation; recipe `accept` clauses are acceptance criteria, not pass logs.
No recipe authorizes a
hash mismatch by itself—the native fail-closed checks remain authoritative.
