# difftest

Harness di differential testing: esegue lo stesso scenario su macOS host e dentro Mosaic,
poi confronta tracce (syscall, messaggi ObjC, output rendering) per individuare divergenze.

- scenari: `tests/differential/scenarios/*.json`;
- esecuzione: `python3 difftest.py --scenario <file> [--baseline <trace>]`.

Le divergenze trovate vanno registrate nel compatibility database come `quirk`.
