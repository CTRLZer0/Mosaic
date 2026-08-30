# Mosaic Plugin SDK

Mosaic Compatibility Studio supports extensions without loading third-party code into the Studio process. Native macOS plugins and Python plugins use the same manifest, the same one-shot request/response protocol, and the same capability model.

The plugin boundary is intentionally small. A contributor should be able to implement a plugin without importing Mosaic source code or linking a private SDK.

## Design goals

- A plugin crash must not crash Compatibility Studio.
- Python and native plugins must have equivalent protocol semantics.
- New contribution types should extend a versioned manifest instead of adding plugin-specific branches to Studio.
- Mosaic data is capability-scoped. A plugin receives only data for capabilities implemented by the host and declared by that plugin.
- Installing a package is not approval. New plugins are disabled by default.
- Approval is tied to a SHA-256 fingerprint of the package contents. Replacing or updating files changes the fingerprint and requires approval again.
- The local Lab Bridge token is never passed to plugins. A plugin cannot bypass its capability grant by connecting back to Studio with a global credential.

Process isolation protects Studio from plugin crashes and dependency conflicts. It is **not** presented as a complete macOS sandbox: a native or Python process still has the permissions granted to an ordinary process launched by the current user. Mosaic's capability model controls Mosaic-owned data and actions, not arbitrary filesystem or network access by the operating system.

## Package layouts

### Python

A Python plugin is a directory ending in `.mosaicplugin`:

```text
MyPlugin.mosaicplugin/
├── mosaic-plugin.json
├── plugin.py
└── ... plugin-owned resources
```

Compatibility Studio locates Python 3 and launches the entry point as:

```text
python3 -I -u plugin.py
```

`-I` keeps the interpreter isolated from user site packages and Python environment variables. `-u` keeps the framed standard streams deterministic.

The dependency-free reference implementation is in `examples/plugins/python-device-health.mosaicplugin`.

### Native macOS

A native plugin is a standard `.bundle` directory:

```text
MyPlugin.bundle/
└── Contents/
    ├── MacOS/
    │   └── MyPluginExecutable
    └── Resources/
        └── mosaic-plugin.json
```

`entryPoint` is resolved relative to `Contents/MacOS`. It must resolve inside the bundle and be executable.

`examples/plugins/native-echo` contains a Foundation-only reference source and manifest. A minimal development build can be packaged with:

```sh
mkdir -p NativeEcho.bundle/Contents/{MacOS,Resources}
xcrun clang -fobjc-arc -framework Foundation \
  examples/plugins/native-echo/main.m \
  -o NativeEcho.bundle/Contents/MacOS/MosaicNativeEcho
cp examples/plugins/native-echo/mosaic-plugin.json \
  NativeEcho.bundle/Contents/Resources/mosaic-plugin.json
```

For distribution, use normal macOS code-signing/notarization practices appropriate to your distribution channel. Mosaic's current local fingerprint approval is not a substitute for platform code-signing trust.

## Manifest v1

`mosaic-plugin.json` is UTF-8 JSON. Current validation caps the manifest at 256 KiB, a package at 4,096 filesystem entries and 512 MiB of fingerprinted contents.

Example:

```json
{
  "formatVersion": 1,
  "identifier": "com.example.mosaic.health",
  "name": "Health Analyzer",
  "version": "1.0.0",
  "minimumMosaicVersion": "0.1.0",
  "runtime": "python3",
  "entryPoint": "plugin.py",
  "capabilities": ["readDeviceSnapshot", "readAOTInventory"],
  "contributions": ["command"],
  "commands": [
    {
      "id": "health-summary",
      "title": "Summarize Device Health",
      "summary": "Summarize the verified mobile snapshot.",
      "symbolName": "heart.text.square"
    }
  ]
}
```

### Runtime

Supported values:

- `nativeExecutable`
- `python3`

A `.bundle` must use `nativeExecutable`. Native executables are not accepted from `.mosaicplugin` packages.

### Contribution points

The schema reserves these stable contribution identities:

- `command`
- `analyzer`
- `diagnosticsCollector`
- `experimentProvider`
- `artifactExporter`
- `compatibilityGenerator`

The first production path is `command`. Declaring a future contribution is metadata only until the host implements the corresponding adapter.

### Capabilities

The manifest can request:

- `readWorkspace`
- `readCompatibilityProject`
- `readDeviceSnapshot`
- `readRuntimeLogs`
- `readAOTInventory`
- `submitEvidence`
- `requestExperiment`
- `requestDiagnostics`
- `publishArtifact`
- `invokeExternalTool`

A request does not imply a grant. The current command host grants only capabilities for which an explicit adapter exists. At the current protocol stage, `readDeviceSnapshot` and `readAOTInventory` are wired to the verified Device Lab session.

A plugin should always inspect `grantedCapabilities` at runtime and treat missing context fields as unavailable.

## Approval and package identity

Compatibility Studio computes a deterministic SHA-256 fingerprint over the validated package tree. Paths, entry types, symlink destinations and regular file contents participate in the digest. Symlinks escaping the package root and unsupported filesystem entries are rejected.

The local approval identity is:

```text
<plugin identifier>|<package SHA-256>
```

Consequences:

1. Copying a new plugin into the Plugins directory discovers it but does not enable it.
2. Enabling the plugin records approval for that exact package fingerprint.
3. Editing, replacing or updating package contents changes the fingerprint.
4. The changed package returns to the disabled state until explicitly approved again.
5. Two packages with the same plugin identifier are both disabled as an ambiguous duplicate.

This is intentionally local approval, not a remote publisher trust system. A future signed plugin source can add publisher identity without weakening this package-level invariant.

## Process protocol v1

Plugin invocation is one-shot. Studio starts a new plugin process, sends one request, receives one response, then expects the process to exit.

This minimizes persistent state, deadlocks and version skew. Long-lived functionality should be modeled as a Studio-owned service with bounded plugin callbacks rather than an indefinitely resident third-party process.

### Framing

stdin and stdout use a four-byte **big-endian** unsigned payload length followed by UTF-8 JSON:

```text
+----------------------+--------------------------+
| uint32 BE JSON bytes | JSON payload             |
+----------------------+--------------------------+
```

Current bounds:

- request JSON: 1 MiB maximum;
- response JSON: 8 MiB maximum;
- stderr diagnostics: 1 MiB maximum;
- default execution timeout: 60 seconds;
- maximum requested timeout inside Studio: 300 seconds.

stdout is protocol-only. Diagnostic text belongs on stderr.

### Request JSON

Swift `Data` fields use JSON's Base64 representation.

Conceptually:

```json
{
  "protocolVersion": 1,
  "requestID": "UUID",
  "method": "command.execute",
  "payload": "BASE64_ENCODED_METHOD_PAYLOAD"
}
```

The response must echo the request UUID:

```json
{
  "protocolVersion": 1,
  "requestID": "UUID",
  "succeeded": true,
  "message": "Completed.",
  "payload": ""
}
```

On a logical failure, return a successful protocol frame with `succeeded: false` and a stable `errorCode`. Exiting non-zero is reserved for process/protocol failures and causes Studio to report stderr as plugin diagnostics.

## `command.execute` payload

The decoded request `payload` contains a `MosaicPluginCommandInvocation` JSON object:

```json
{
  "commandID": "health-summary",
  "grantedCapabilities": ["readDeviceSnapshot", "readAOTInventory"],
  "deviceSnapshot": { "...": "..." },
  "aotInventory": [ { "...": "..." } ]
}
```

Fields not granted or not currently available are omitted/null. A plugin must not assume that a capability it declared appears in `grantedCapabilities`.

The Device Lab models are versioned as part of the Mosaic shared semantic layer. They contain technical device information, runtime health, AOT records and support-pack state, but do not expose UDID or device serial numbers.

## Environment

Studio passes a small sanitized environment instead of cloning its complete process environment. Plugin code must not depend on `DYLD_*`, `PYTHONPATH`, shell initialization or arbitrary Studio environment variables.

The runner provides plugin identity/protocol metadata through `MOSAIC_PLUGIN_*` environment variables. These are informational; authorization is determined by the invocation grant, not by environment variables.

## Writing a robust plugin

A plugin should:

- validate the four-byte frame length before allocating;
- reject unsupported `protocolVersion` values;
- preserve `requestID` exactly;
- keep stdout free of logs and progress text;
- cap any data structures built from Mosaic input;
- accept absent capabilities/context gracefully;
- return stable error codes for expected failures;
- keep commands deterministic where possible;
- write artifacts only when the relevant contribution/capability is implemented and granted;
- never attempt to discover or read Compatibility Studio's Lab Bridge token.

## Adding a new Mosaic capability

A new capability should not start in a view controller or plugin-specific switch statement. The intended extension sequence is:

1. add a semantic capability to the shared manifest model;
2. implement a host adapter with explicit bounded input/output;
3. add the capability to the host's supported grant set;
4. expose only the minimum semantic data necessary;
5. add tests/reference behavior;
6. update Studio UI so the user can understand what the capability grants;
7. only then allow plugins to consume it.

This keeps the plugin API understandable and prevents the extension surface from becoming a collection of application-specific escape hatches.
