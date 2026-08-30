# Mosaic Runtime & Toolchain Sources

Mosaic can discover installable runtimes, compilers, SDKs and command-line tools from multiple HTTPS catalog sources.

The built-in source is the public [`CTRLZer0/Mosaic-Packages`](https://github.com/CTRLZer0/Mosaic-Packages)
release catalog, so it remains reachable even when the Mosaic source repository is private.

The terminal exposes the same catalog-backed package manager used by Settings:

```sh
mosaic install curl
mosaic install node python
mosaic list
mosaic update
```

Names are resolved against package IDs, display names and exported commands, so
`curl` does not require knowing its internal reverse-DNS ID. If a package is
already ACTIVE, `mosaic install` is an offline-safe no-op. Additional catalogs
can be added from Settings; their manifests use the same dependency, hash and
atomic activation rules as the official source.

Homebrew formula metadata and bottles target macOS (for example, Homebrew's
API publishes `arm64_*` macOS bottle URLs), so those binaries cannot be copied
directly to iPadOS. A Homebrew-derived package must be republished as a Mosaic
iOS/arm64 provider with a signed manifest and artifact; Mosaic rejects a plain
Homebrew bottle instead of installing an incompatible executable.

A source is **discovery metadata plus executable packages**. Adding a third-party source therefore establishes trust in that publisher. Mosaic still validates package structure, artifact size and SHA-256, patches/signs supported Mach-O images locally, activates versions atomically and keeps rollback state, but those checks do not make untrusted program logic safe.

## Catalog

A source URL points to a UTF-8 catalog:

```ini
catalog_schema=1
manifest=https://example.org/mosaic/node.manifest
manifest=https://example.org/mosaic/tools.manifest
```

Relative `manifest=` URLs are allowed when they resolve to HTTPS.

## Package manifest

Each manifest describes one package and one or more platform artifacts:

```ini
schema=1
id=com.example.tool.ripgrep
name=ripgrep
summary=Fast recursive text search.
kind=tool
category=utility
audience=all
channel=stable
version=15.1.0
provider_abi=1
minimum_mosaic_abi=2
bootstrap=false
auto_update=false
depends=
commands=rg

[[artifact]]
platform=ios
arch=arm64
url=https://example.org/mosaic/ripgrep-15.1.0-ios-arm64.zip
sha256=<64 lowercase or uppercase hex characters>
entry=lib/GenericDarwinCLIProvider.dylib
symbol=mosaic_runtime_provider_v1
size=<exact archive byte size>
```

### Identity

Use a stable reverse-DNS package ID controlled by the publisher, for example `com.example.tool.ripgrep`.

`org.mosaic.*` is reserved for the built-in Mosaic source. Mosaic refuses installation of that namespace when it is supplied by a third-party source.

### Categories

Supported categories are:

- `runtime`
- `compiler`
- `toolchain`
- `package-manager`
- `utility`
- `sdk`

### Audience

`audience` affects recommendations only. It never grants capabilities or prevents manual installation.

- `developer`
- `end-user`
- `all`

Older manifests without `audience` are treated as `all`.

### Dependencies

`depends=` accepts comma-separated package IDs. Mosaic resolves dependencies before installation and rejects cycles or missing dependencies.

Example:

```ini
depends=com.example.sdk.base,com.example.tool.linker
```

### Automatic updates

`auto_update=true` does **not** give a third-party source permission to silently install a new package. Third-party packages become eligible for automatic updates only after the user has explicitly installed them.

Built-in Mosaic bootstrap packages may be installed automatically when marked both `bootstrap=true` and `auto_update=true`. This is how the official curl package is maintained.

## Source priority

The built-in Mosaic source always has highest priority. User sources retain their configured order. When two enabled sources expose the same package ID, the higher-priority source owns discovery for that ID; a lower-priority source does not win merely by advertising a larger version number.

This avoids version-number based repository hijacking.

## Periodic checks

Each source stores its own minimum check interval. Mosaic currently exposes intervals from one hour through one week.

Checks occur in two ways:

1. whenever Mosaic becomes active, if the source is due;
2. through iOS `BGAppRefresh`, as a best-effort background check.

The selected interval is a **minimum**, not a guaranteed wall-clock schedule. iOS decides when background refresh time is actually granted.

Failed background checks are retried later and never deactivate the currently installed package version.

## Publishing with the repository helper

Mosaic includes `scripts/runtime_publish.py` for deterministic package metadata generation:

```bash
python3 scripts/runtime_publish.py \
  --artifact ./ripgrep-15.1.0-ios-arm64.zip \
  --output ./ripgrep.manifest \
  --package-id com.example.tool.ripgrep \
  --name ripgrep \
  --summary "Fast recursive text search." \
  --kind tool \
  --category utility \
  --audience all \
  --channel stable \
  --version 15.1.0 \
  --commands rg \
  --url https://example.org/mosaic/ripgrep-15.1.0-ios-arm64.zip \
  --entry lib/GenericDarwinCLIProvider.dylib \
  --catalog ./catalog.txt \
  --manifest-url https://example.org/mosaic/ripgrep.manifest
```

The helper calculates the artifact SHA-256 and exact byte size and can update a catalog without duplicating an existing manifest URL.

## Security expectations

Third-party source publishers should:

- use HTTPS for catalogs, manifests and artifacts;
- publish immutable versioned artifacts;
- keep package IDs stable;
- avoid claiming another publisher's namespace;
- use the smallest command/capability surface necessary;
- publish reproducible build instructions where practical.

Mosaic should continue treating every package as untrusted guest/userland code and enforce the session sandbox and capability model regardless of source.
