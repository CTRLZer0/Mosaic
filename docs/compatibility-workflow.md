# Compatibility workflow for an app corpus

Use the Dependency Engine to prioritize reusable provider work across apps.
Static symbol coverage, successful entry, and working UI/input are separate
acceptance criteria. This workflow prepares evidence; it does not declare apps
supported or launch them automatically.

## 1. Preserve each guest and its inventory

Keep the original bundle unchanged and record its bundle identifier, version,
and build. A local mirror must preserve bundle-relative paths. Recover the
runner's `dependency-map.plist` from the same guest/cache generation.

The map's `images` and `promotedImages` are hot/materialized sets, **not the
complete closure**. Copy all `dependencyGraph` keys and edge targets. For the
supplied Xcode run, the map enumerates 623 images while the recovered mirror
contains only 85. Including edge targets and promoted images brings the required
inventory to 625 paths. An audit of those 85 cannot establish closure coverage.
`missing-images.json` lists the paths still needed, including cold dependencies.

Graphs can themselves omit dynamic loads and deferred subtrees. A complete
graph audit proves coverage only of its enumerated images. Errors such as an
image without arm64 must remain visible until its relevance is resolved; do
not silently convert unreadable import tables into empty successful scans.

Create a corpus manifest (paths relative to the manifest):

```json
{
  "apps": [
    {
      "id": "editor-1",
      "guest": "guests/Editor.app",
      "dependencyMap": "evidence/editor/dependency-map.plist",
      "runtimeLog": "evidence/editor/run.log"
    },
    {
      "id": "drawing-2",
      "guest": "guests/DrawingMirror",
      "dependencyMap": "evidence/drawing/dependency-map.plist",
      "bundleId": "org.example.Drawing",
      "version": "2.0",
      "build": "200"
    }
  ]
}
```

`runtimeLog` is optional and must contain a single run. `Info.plist` supplies
identity when available; explicit identity fields describe recovered mirrors.
The report preserves the source paths, registry/engine/manifest hashes, map
hash, and log hash/run ID. These establish provenance, not a full guest-content
attestation. Missing identity remains unknown.

## 2. Audit and prioritize

```bash
cmake --build build-host-tools --target mosaic_compat
python3 scripts/compatibility_workflow.py corpus.json \
  --output /tmp/mosaic-corpus-before \
  --shim-root ios/MosaicAOT/.build/sym/Debug-iphoneos \
  --generate
```

The command exports a fresh registry from `mosaic-compat`; it never introduces
another routing table. Use a **new output directory** for every pass.

The audit follows arm64 iOS dylib re-exports from SDK TAPI v4 documents,
including the component libraries embedded in `libSystem.B.tbd`. Unrelated
documents, undefined symbols, and exports restricted to other architectures
do not contribute to that coverage. An unsupported dylib TAPI format fails
explicitly instead of silently producing a misleading result.

Outputs:

- `SUMMARY.md` and `workflow.json`: per-app scope, strong missing symbols,
  runtime evidence, and provider priorities ranked by affected apps.
- `<app>/audit.json`: complete audit of available images, including weak gaps
  and parse errors; `<app>/missing-images.json`: missing graph paths.
- `<app>/runtime.json`: first diagnostic and later crash evidence, with line
  numbers. An earlier loader failure remains visible even when an exception
  masks it. Temporal order alone does not establish causation.
- `required-symbols.json`: deduplicated strong gaps across the corpus, preserving
  app and importing-binary provenance. Unrouted gaps remain visible.
- `candidate-shims/`: isolated output from the existing `shimgen`, plus its
  typed implementation review manifest. Weak gaps do not drive this work queue.

Generated class/data exports are candidates for review, not proof of correct
semantics. A constant-name heuristic is not an ABI/value specification. Verify
data layout and value against Apple references; functions, Swift calls, and
unknown signatures require typed implementations. An incomplete inventory
produces a partial work queue and a failing completeness gate.

Prefer native equivalents and existing facades. Fix each provider once for all
affected apps. Do not attach sources through guest-specific project edits.
The workflow only generates isolated review artifacts; after reviewing them,
use the normal build's provider-based staging. Corpus generation does not
automatically replace that build's generated sources.

## 3. Re-audit the packaged result

After rebuilding and packaging:

```bash
python3 scripts/compatibility_workflow.py corpus.json \
  --output /tmp/mosaic-corpus-after \
  --shim-root ios/MosaicAOT/.build/sym/Debug-iphoneos \
  --baseline /tmp/mosaic-corpus-before/workflow.json \
  --packaged-host /tmp/MosaicMobile.app
```

Every runner slot is signature-checked and audited against **its own** embedded
Frameworks directory. A symbol present in slot 0 cannot compensate for its
absence in slot 1. The package is read, never modified. Per-runner reports are
written beside the app's audit. This verifies static exports/re-exports and
signatures; it is not a device dyld test.

`delta` records before/after counts, resolved gaps, and newly introduced gaps.
Changed or incomplete image inventories are explicitly non-comparable, so a
smaller scan cannot masquerade as a verified reduction. Matching inventories
alone do not prove matching binary contents; retain the source/version evidence.

Exit codes: **0** means the supplied static gates passed, **1** means strong
gaps or packaged-runner checks failed, **2** means incomplete/unverified graph
coverage, scan errors, or invalid inputs. A run without `--packaged-host` has
not checked a signed package. No exit code means runtime/UI support is verified.
Native-forwarded classifications retain the underlying audit's assumptions;
private iOS runtime exports still need real-device validation.

## 4. Validate on device, sequentially

After the static gates pass, use the existing harness, one guest at a time:

```bash
scripts/test_mobile_apps.sh --no-build --app-id org.example.Editor
```

Use `Documents/Automation/<run-id>.logname` to retrieve the exact run log. Keep
device/OS, installed package, guest identity, and screenshot/input observations
with the run. Re-run the workflow with that log attached to its corpus entry.

Classify the evidence before changing code: host failure before scene creation;
launch preparation failure; dyld failure; runtime crash after guest entry; or
UI/render/input failure. Absent milestones do not prove a freeze, and
`runner-running` alone does not prove entry or working UI. The log classifier
is conservative and does not substitute for the harness's UI acceptance tests.

If device behavior contradicts static coverage, improve the engine or the
semantic contract before the next app workaround. Do not reboot routinely.

## Supplied Xcode log: actionable evidence

The log reaches guest `main + 224` and records an `NSInvalidArgumentException`
for `+[NSString stringWithUTF8String:]` receiving NULL. It is a guest runtime
crash, not a Mosaic host freeze. A failed fault-in of
`libIDEApplicationLoader.dylib` precedes the exception.

One specific hypothesis to validate is loader diagnostic lifetime: the current
`MosaicRequestGuestImageFaultIn` consumes `dlerror()` around its callback, while
`dlopen` preserves a failed load's diagnostic only for selected plugin paths.
A failed non-plugin fault-in may therefore leave the caller without its original
loader error. Preserve and test this contract generically when addressing the
runtime issue; the supplied log alone cannot prove the NULL came from
`dlerror()`. Do not generate an arbitrary shim or patch NSString to hide it.

The local `/Applications/Xcode.app` is version 26.2, whereas the supplied log
identifies 27.0/build 25183.90.16. Auditing the installed development Xcode would
therefore substitute a different guest. Use the matching recovered mirror and
complete its missing inventory first.

## Validation of the workflow (2026-09-05)

The same local Xcode mirror and MosaicHello bundle were audited before and
after correcting SDK dylib re-export discovery. Each of the four signed runner
packages was checked independently.

| Available guest inventory | Strong gaps before | Strong gaps after | Coverage limit |
| --- | --- | --- | --- |
| Xcode 27.0 mirror | 2,796 | 1,906 | 85/625 images present; two arm64 import scans failed |
| MosaicHello | 2 | 0 | Available files scanned; no planner map supplied |

These reductions correct false missing-symbol reports; they are not new runtime
implementations or proof that either app now works. All four local runner
signatures verified, with matching per-runner counts. No device launch was
performed during this tooling change. The workflow correctly returned exit 2
for incomplete/unverified graph coverage.

Validation: 27 audit/workflow regression tests and 7 shimgen tests passed. The
two audit/workflow suites are registered with CTest. On this Mac, CTest's
initially selected Homebrew Python had a broken `pyexpat`/libexpat dependency;
selecting the working `python3` interpreter in the local build configuration
allowed both suites to pass without changing the system installation.
