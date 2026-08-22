# Differential testing

Scenari di confronto comportamentale macOS ↔ Mosaic.

- `scenarios/*.json`: definizione degli scenari (app, interazioni, trace da raccogliere);
- esecuzione tramite `tools/difftest/difftest.py`;
- le divergenze confermate diventano righe nella tabella `quirks` del compatibility database.
