# Startup inspection performance

## Implemented on 2026-09-06

`MachOLoader::inspectImage` now reads the FAT table, selected Mach-O header/load
commands, and export trie separately. It does not allocate or copy the entire
image merely to inspect it. All dependency, segment, section, export, signature
range and architecture metadata remains available through the existing API.
File-backed ranges are checked against the actual selected slice size; the
smaller header buffer is checked separately before dereferencing commands.

This applies to every inspection, with or without a prepared app cache,
including mobile architecture detection, runtime preflight, and dependency
inspection. It does not skip signature verification or change provider routing.
Full image materialization retains its complete file buffer and existing checks.
The optional `ImageInspectionStats` overload exposes logical bytes copied into
parser buffers and read operations; these are not physical storage I/O counters.

The dependency graph also avoids copying an importer's complete segment/export
metadata while expanding its edges, and resolves each system dependency once
instead of twice. References are reacquired after node-vector growth.

## Measurement

A local mirror containing 85 Xcode 27 Mach-O images was inspected using the
before/after loader libraries. The original guest was left unchanged. The
serialized architectures, slice locations, dependencies, run paths, weak and
re-export indexes, segments, sections, linkedit ranges and exports matched
byte for byte. This is an available-image sample, not a complete Xcode closure
or evidence that Xcode runs on iOS.

| Measurement | Before | After |
| --- | ---: | ---: |
| First observed inspection pass | 349.9 ms | 35.9 ms |
| Repeated inspection passes | 117.3–120.1 ms | 37.2–37.6 ms |
| Logical bytes read into parser buffers | 328,189,472 | 6,247,944 |

Repeated inspection was approximately 3.2 times faster and logical bytes read
fell by 98.1%. Measurements ran on the development Mac, with alternating
before/after order for repeated passes. The OS filesystem cache was not purged;
the first observed pass must not be described as a controlled cold-storage test.
These are inspection times, not full app-launch times.

## Validation and remaining device gate

The loader tests passed on macOS, including the full materialization/signature
checks, and passed again with AddressSanitizer and UndefinedBehaviorSanitizer.
New cases cover a 128 MiB sparse thin image with a distant export trie, FAT64
slice-relative exports, truncated files, and a 25-node graph that grows while
expanding root edges. The sparse inspection copies less than 1 KiB into parser
buffers. Graph symbol-resolver contracts also passed.

The current iOS host and runners built and were installed on the connected iPad
Pro M4. Before launch, a fresh registry and the local MosaicHello inventory audit
reported zero strong or weak missing imports. Planner-map coverage remained
unverified. The sequential device harness launched `dev.mosaic.Hello`, loaded
its guest image, then recorded SIGSEGV in `mosaicGuestEnter+116` (address 0x50),
without evidence of guest main/UI readiness. This does not establish the crash's
cause and prevents confirming complete cold/warm launch improvements.

Run ID: `20260906-131830-1-dev.mosaic.Hello`. Local evidence is retained under
`/tmp/mosaic-startup-perf-20260906/`, including `hello-device.log`,
`hello-runtime-evidence.json`, the pre-launch audit, host build log, and benchmark
before/after metadata. The dedicated guest log/screenshot downloads were absent;
the harness result JSON retained the captured runner output used for analysis.

## Further opportunities, not implemented in this change

- Runtime preflight currently materializes the main image and each private dylib
  to derive mapping size/entry information, then discards the mapping. Extracting
  one shared layout validator could remove those allocations and copies while
  keeping the materializer's overlap, overflow, entry and size checks identical.
- First preparation copies the complete guest bundle before transforming and
  signing images. Measure resource copying separately from Mach-O rewriting and
  signing before choosing cloning or incremental staging; preserve the original
  guest and the canonical provider packaging rules.
- A prepared-bundle cache hit still enumerates stale cache families synchronously.
  Moving maintenance off the launch path requires coordination with active
  runner leases so cleanup cannot delete a concurrently used bundle.

Before quoting complete launch gains, resolve/classify the runner entry failure
and measure first usable UI and input over repeated device runs. Compare the
same guest version and signed package with explicitly recorded prepared-cache
state. Do not delete unrelated user caches or reboot the device to manufacture
a cold sample.
