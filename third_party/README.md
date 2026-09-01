# third_party

Policy for external dependencies such as ANGLE and MoltenVK.

1. Each dependency lives in its own subdirectory, ideally as a Git submodule pinned to a verified commit.
2. Before integration, update the matrix in `docs/LICENSING.md` with provenance, SPDX license, integration model, and impact on the project's licensing.
3. Never modify vendored upstream sources directly. Local changes must be maintained as reproducible patches under `patches/<dependency>/*.patch` and applied by the build process.
4. Complete upstream license texts must be copied into `third_party/licenses/`.

Current status:

| Dependency | Pinned commit | Notes |
|---|---|---|
| `ANGLE` | `8076064` | shallow clone of `main`; consider moving to a `chromium/XXXXX` snapshot branch for improved stability |
| `MoltenVK` | `1484e7f` | shallow clone of `main`; external dependencies are fetched through `Scripts/fetch_dependencies` |

Neither dependency is currently wired into the CMake build. Graphics integration (WS-4) will be enabled through dedicated options such as `MOSAIC_ENABLE_ANGLE` and `MOSAIC_ENABLE_MOLTENVK`.
