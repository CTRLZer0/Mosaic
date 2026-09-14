# Mosaic compatibility runtime integration

The Dependency/Compatibility Engine implementation now lives in the pinned
`third_party/MosaicToolchain` submodule and is built from there.

This directory intentionally retains Mosaic-owned runtime shims under `shims/`.
Those shims are runtime payloads, not part of the portable engine source.

Legacy script/tool entry points remain as forwarding wrappers so existing
commands continue to work while the implementation has one source of truth.
