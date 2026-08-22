# api-diff

Diff automatico delle API tra macOS e iOS a partire dai dump degli SDK.

Output JSON (`mosaic.api-diff/1`) con tre categorie:

- `missing_on_ios`: simboli/classi assenti su iOS → candidati per re-implementazione;
- `signature_mismatches`: firme divergenti → candidati per traduzione;
- `forwardable`: simboli identici → inoltro diretto al runtime nativo.

L'output alimenta `tools/shimgen` e il compatibility database (`db/`).

Uso:

```bash
python3 api_diff.py --macos-sdk <dump> --ios-sdk <dump> --output diff.json
```
