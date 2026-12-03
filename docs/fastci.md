# FastCi build acceleration

Mosaic can use [FastCi](https://github.com/seregonwar/FastCi) as a drop-in
compiler and linker cache. FastCi is not required to build Mosaic: when the
`fastci` executable is absent, CMake configures exactly as before.

## How it is wired

`cmake/MosaicFastCi.cmake` configures CMake's native launcher hooks:

- `CMAKE_<LANG>_COMPILER_LAUNCHER` for C, C++ and, on Apple hosts, Objective-C
  and Objective-C++.
- `CMAKE_<LANG>_LINKER_LAUNCHER` for non-MSVC toolchains.
- For the Xcode generator, generated `clang`/`clang++` launchers wired through
  the `C_COMPILER_LAUNCHER` and `CXX_COMPILER_LAUNCHER` build settings, because
  CMake's compiler-launcher variables are ignored by Xcode.

Each compile or link becomes:

```text
fastci wrap [--cache-dir DIR] [--verify-inputs MODE] [--remote-cache URL] -- <compiler> <args>
```

No target, source, Xcode project or provider configuration changes are
required. The same build graph is used with or without the cache. External
The AOT runner uses `scripts/setup_fastci_xcode.sh` to create the same
launchers and pass them as `C_COMPILER_LAUNCHER`/`CXX_COMPILER_LAUNCHER` build
settings. The launchers also clear the deployment-target variables Xcode 26
exports to build phases, which would otherwise abort clang with
`conflicting deployment targets`. The standalone Qt QPA validation job runs
without FastCi: Xcode refuses compiler launchers for explicit-module targets
unless the launcher understands module outputs, and FastCi deliberately falls
back to a direct compile for them.

## Enabling it

`MOSAIC_USE_FASTCI` defaults to `AUTO`: FastCi is used when it is found on
`PATH`, in the `FASTCI` environment variable, or through
`MOSAIC_FASTCI_EXECUTABLE`.

```bash
# Try it without touching the environment
cmake -S . -B build -G Ninja \
  -DMOSAIC_USE_FASTCI=ON \
  -DMOSAIC_FASTCI_EXECUTABLE=/path/to/fastci

# Or let AUTO pick it up from PATH
cmake -S . -B build -G Ninja
```

On Windows, run the configure command from a Visual Studio developer shell so
the same `cl.exe`, `ninja.exe` and Windows SDK are used by CMake and FastCi:

```powershell
cmake -S . -B build -G Ninja `
  -DMOSAIC_USE_FASTCI=ON `
  -DMOSAIC_FASTCI_EXECUTABLE="C:/Tools/fastci/fastci.exe"
cmake --build build --parallel
fastci cache stats --cache-dir build/.fastci-cache
```

## Options

| CMake option | Default | Purpose |
|---|---|---|
| `MOSAIC_USE_FASTCI` | `AUTO` | `AUTO`, `ON` (fail when missing) or `OFF`. |
| `MOSAIC_FASTCI_EXECUTABLE` | empty | Explicit path to `fastci`; empty uses `PATH`, `FASTCI` or `FASTCI_EXECUTABLE`. |
| `MOSAIC_FASTCI_CACHE_DIR` | `<source>/.fastci-cache` | Local CAS/statcache directory shared by all build trees. Empty uses FastCi's per-build default. |
| `MOSAIC_FASTCI_VERIFY_INPUTS` | `sample` | Statcache verification: `fast`, `sample` or `strict`. |
| `MOSAIC_FASTCI_REMOTE_CACHE` | empty | Optional `http://`, `https://` or `file://` Remote CAS URL. |
| `MOSAIC_FASTCI_REMOTE_READ_ONLY` | `OFF` | Read-only Remote CAS, recommended for pull requests. |
| `MOSAIC_FASTCI_LINK_CACHE` | `ON` | Cache link steps on GCC/Clang toolchains. |
| `MOSAIC_FASTCI_PP_CACHE` | `OFF` | Let FastCi attempt its preprocessor cache for macro-computed includes. |

A launcher configured externally (for example by the FastCi GitHub Action or by
setting `CMAKE_C_COMPILER_LAUNCHER` in the environment) is never overwritten.

## Local cache statistics

```bash
fastci cache stats --cache-dir <MOSAIC_FASTCI_CACHE_DIR>
fastci doctor --cache-dir <MOSAIC_FASTCI_CACHE_DIR>
fastci cache gc --max-mb 4096 --cache-dir <MOSAIC_FASTCI_CACHE_DIR>
```

## GitHub Actions

The main macOS CMake job and the manual `FastCi` workflow both install the
FastCi action, restore the local CAS through `actions/cache`, and feed the
installed binary/cache into Mosaic's CMake module:

```yaml
- uses: seregonwar/FastCi@v0.2.0
  id: fastci
  with:
    version: v0.2.0
    cache-enable: 'true'
    cache-key-prefix: mosaic-cmake
    enable-cmake-launcher: 'false'
    verify-inputs: sample
    remote-cache: ${{ vars.FASTCI_REMOTE_CACHE }}
    remote-token: ${{ secrets.FASTCI_REMOTE_TOKEN }}

- run: >-
    cmake -B build -G Ninja
    -DMOSAIC_USE_FASTCI=ON
    -DMOSAIC_FASTCI_EXECUTABLE="${{ steps.fastci.outputs.fastci-path }}"
    -DMOSAIC_FASTCI_CACHE_DIR="${{ steps.fastci.outputs.cache-dir }}"
```

The action's cache key is scoped per runner OS/architecture and commit SHA,
with a restore-key prefix, so the first run after a change is cold and later
runs restore the previous CAS. `FASTCI_REMOTE_CACHE` and
`FASTCI_REMOTE_TOKEN` are optional repository variables/secrets; when present
they enable a shared Remote CAS (read-only automatically on pull requests).

FastCi applies to CMake/Ninja, the iOS mobile host, the AOT runner and the Qt
QPA Xcode builds through the generated wrappers. SwiftPM does not expose a
compiler-launcher contract and keeps its native path; the SwiftPM job is kept
short and runs on an Intel runner to avoid Apple-silicon queueing.

## Known limits

- **MSVC debug information.** FastCi currently treats `/Zi`/`/ZI` MSVC
  compilations as uncacheable because they emit sidecar PDB state. `Release`
  builds without debug info are the intended cache target; `Debug` and
  `RelWithDebInfo` remain pass-throughs on Windows.
- **MSVC links.** FastCi passes MSVC link steps through, so Mosaic links at
  normal speed on Windows. GCC, Clang and MinGW link steps can be cached.
- **Working directory.** Debug-info builds embed the working directory, so a
  cache hit requires the same checkout path. This is inherent to the compiler
  output, not specific to FastCi.
- **Remote CAS tokens.** `MOSAIC_FASTCI_REMOTE_CACHE` is part of the generated
  launcher command. Keep `FASTCI_REMOTE_TOKEN` in the environment or in a
  GitHub secret instead of a CMake cache entry so it does not land in build
  files.
