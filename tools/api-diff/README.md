# api-diff

Automatically compares macOS and iOS APIs using SDK dumps.

The tool emits JSON in the `mosaic.api-diff/1` format with three categories:

- `missing_on_ios`: symbols or classes unavailable on iOS → candidates for reimplementation;
- `signature_mismatches`: APIs with incompatible signatures → candidates for translation or adaptation;
- `forwardable`: matching symbols → candidates for direct forwarding to the native runtime.

The generated report feeds `tools/shimgen` and the compatibility database under `db/`.

## Usage

```bash
python3 api_diff.py --macos-sdk <dump> --ios-sdk <dump> --output diff.json
```
