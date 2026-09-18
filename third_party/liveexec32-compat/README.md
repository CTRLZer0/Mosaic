# LiveExec32 compatibility snapshot

This directory contains selected compatibility metadata and ABI declarations
from LiveContainer/LiveExec32 branch dev, pinned at commit
3f0390e1b2725a2d3c9ab6f3976650a5a295ffba.

The snapshot is intentionally not an alternate execution provider. Mosaic
Legacy32 remains responsible for loading, ARM32/AOT32 execution, Objective-C
bridging, VFS, lifecycle, graphics, audio, networking and process isolation.

Imported material is used as compatibility data:

- generated.plist: captured iOS 10 Objective-C method encodings.
- generated-framework-map.plist: framework ownership corrections used by the
  guest shim generator.
- bridge_abi/*.h: stable guest/host bridge ABI declarations for selected
  frameworks and Objective-C/block/Foundation marshalling.

Runtime implementations from LiveExec32 are adapted selectively into Mosaic
modules only when a Mosaic source file records the exact provenance. Dynarmic
execution, page tables, JIT ownership and LiveContainer lifecycle are not
imported.

Upstream is Apache-2.0. The full license is preserved at
third_party/licenses/LiveExec32-Apache-2.0.
