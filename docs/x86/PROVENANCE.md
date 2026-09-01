# x86-64 translation provenance

This experimental backend is Mosaic-owned code under `AGPL-3.0-only`.

## Design references

The implementation was informed by public reverse-engineering/documentation of Rosetta 2, principally:

- FFRI Project Champollion: <https://github.com/FFRI/ProjectChampollion>
  - used as an architectural reference for Rosetta 2 AOT concepts, the existence of x86/ARM address maps, AOT publication behavior and the documented AOT register convention;
  - Project Champollion tooling is Apache-2.0; no source from its tools is copied into this backend.
- Inokinoki/attesor: <https://github.com/Inokinoki/attesor>
  - used as a research reference for decoder invariants, explicit guest CPU context, guest-stack separation, runtime exits and the decomposition of ISA translation from Linux ABI handling;
  - no reconstructed Rosetta implementation code, Apple binary bytes, opcode tables or runtime machine code is copied into Mosaic.

Apple Rosetta binaries, caches, proprietary runtime code and extracted machine code are **not** distributed with Mosaic and are not required to build the backend.

## Mosaic reuse

The AArch64 emitter is a genericized continuation of the dependency-free encoder approach developed in Mosaic's own experimental ARM32 AOT branch (`feature/native-ios-arm32`). It is not derived from LLVM, Dynarmic, Oaknut, QEMU or Rosetta source code.

The new layer also directly reuses Mosaic-owned contracts from `src/loader`, `src/aot`, `src/exec` and the existing `src/dbt` placeholder rather than importing third-party translation frameworks.

## Clean implementation rule

Research material may be used to understand observable architecture and ABI behavior. New source added here must be written against public ISA specifications, Mosaic interfaces and independently expressed behavior. Do not paste decompiler output, proprietary Apple implementation code or third-party source into this tree unless its license/provenance is reviewed and the required notices are added first.
