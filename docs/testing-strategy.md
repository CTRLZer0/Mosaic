# Mosaic testing strategy

Mosaic tests are organized by the cheapest layer that can prove a behavior.
A regression should move downward in this pyramid whenever possible.

## Layers

1. **Unit** — pure algorithms, parsers, state machines, bounds and policy.
2. **Contract** — boundaries between Mosaic subsystems or generated artifacts.
3. **Fixture E2E** — controlled Mach-O/app fixtures exercising several modules together.
4. **Host E2E** — real host tools and compatibility workflows.
5. **Device E2E** — signed iOS/iPadOS runners, UIKit/AppKit translation and device-only behavior.

Device tests are evidence that the lower layers model reality; they are not the first place
to encode a regression unless the behavior cannot be reproduced below the device boundary.

## Regression rule

For every production bug:

- preserve the failing input or smallest equivalent fixture;
- add the narrowest deterministic regression test before or with the fix;
- prefer a contract test when the failure crossed a subsystem boundary;
- update the Compatibility/Dependency Engine when runtime evidence exposed a prediction gap;
- keep device tests sequential when they share runners or the installed Mosaic host.

## CTest labels

The host suite exposes labels such as `unit`, `contract`, `loader`, `runtime`,
`compatibility`, `ipc`, `graphics`, `process`, `input`, `windowserver`,
`localization`, `regression`, `fixture`, and `python`.

Examples:

```bash
ctest --test-dir build-tests -L compatibility --output-on-failure
ctest --test-dir build-tests -L loader --output-on-failure
ctest --test-dir build-tests -L regression --output-on-failure
ctest --test-dir build-tests --output-on-failure -j 8
```

A clean host configuration should enable `MOSAIC_BUILD_TESTS=ON`; do not use an old build
directory with tests disabled as evidence that the repository has no tests.

Python contracts deliberately use the `python3` resolved from the active environment and
probe required standard-library modules during CMake configuration. This avoids silently
selecting a broken alternative interpreter while preserving normal CI PATH behavior.
