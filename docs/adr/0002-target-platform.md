# ADR 0002: Target platform — physical iPad over the network

- **Status:** accepted
- **Date:** 2026-08-22

## Context

The runtime must execute on real ARM64/ARM64e hardware. The options considered were the iOS Simulator on a Mac host, Mac Catalyst, and a physical iPad. Having a development iPad available on the local network with Developer Mode enabled makes it possible to develop directly on real hardware, which is the only faithful environment for Mach-O behavior, PAC, and native Darwin forwarding.

## Decision

1. **Primary integration target:** a physical ARM64e iPad running the supported iPadOS release, with **Developer Mode enabled**. Device identifiers, hostnames and OS build fingerprints are local configuration and are never committed.
2. **Deployment:** `xcrun devicectl device install app --device <id>` over USB or the local network, signed with an available *Apple Development* identity and matching provisioning profile discovered from the developer environment.
3. **Secondary target:** a physical ARM64e iPhone using the same workflow for architecture-compatibility validation.
4. **Daily development environment: ARM64 Mac host** — it provides matching Mach-O/ARM64 semantics for most development work. Unit and smoke tests run there and in CI; physical devices are the integration stage.
5. The iOS Simulator is **not** a target. Its simulator runtime and libraries do not reproduce the native-device environment closely enough for Mosaic's forwarding model.

## Known constraints and risks

- **Dynamic code signing:** iPadOS requires executable pages to originate from code accepted by the platform's code-signing policy (`CS_KILL`). `MAP_JIT` requires the *dynamic-codesigning* entitlement, which is not provided by standard Apple Development certificates. Practical implications:
  - the DBT backend prioritizes **AOT translation** embedded in the signed bundle rather than runtime code emission;
  - JIT remains a conditional execution path, requiring either dedicated platform support or debugger-based attachment;
  - the custom loader must treat guest images as data and produce metadata for the execution backend rather than assuming arbitrary executable mappings are available.
- iPadOS 27.0 is a beta build. ABI or platform behavior may change between beta releases, so test baselines must be reviewed after OS upgrades.

## Consequences

- WS-1 initially produces a *parser + relocator* pipeline that feeds the execution backend rather than a drop-in dyld replacement that directly executes arbitrary mapped guest code.
- CI is split into two stages: host validation (fast, on every push) and device integration (manual or scheduled).
