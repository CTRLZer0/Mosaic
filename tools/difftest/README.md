# difftest

Differential-testing harness that runs the same scenario on native macOS and inside Mosaic, then compares collected traces such as syscalls, Objective-C messages, and rendering output to identify behavioral divergences.

- scenarios: `tests/differential/scenarios/*.json`;
- execution: `python3 difftest.py --scenario <file> [--baseline <trace>]`.

Confirmed divergences should be recorded in the compatibility database as `quirk` entries.
