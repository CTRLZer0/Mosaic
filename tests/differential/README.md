# Differential testing

Behavioral comparison scenarios for macOS ↔ Mosaic.

- `scenarios/*.json`: scenario definitions describing the application, interactions, and traces to collect;
- execution is handled through `tools/difftest/difftest.py`;
- confirmed divergences are recorded as rows in the compatibility database's `quirks` table.
