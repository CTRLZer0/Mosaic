# MosaicNotes

`MosaicNotes` is a controlled ARMv7/iOS UIKit guest used to drive Mosaic Legacy32 and AOT32 end-to-end without third-party application assets or ROMs.

The app deliberately exercises a broad but deterministic compatibility surface:

- programmatic `UIWindow`, navigation, table, search, labels, buttons and text editing;
- note create/edit/delete with `UIAlertController` block callbacks;
- JSON persistence through Foundation and the Mosaic guest filesystem;
- raw BSD networking (`getaddrinfo`, `socket`, `connect`, `send`, `recv`);
- Objective-C ARC, weak references, blocks, collections and fast enumeration.

## Build

Run:

```sh
./examples/legacy32/MosaicNotes/build.sh
```

The build uses the current iPhoneOS SDK **headers** but links against the minimal ARMv7 `.tbd` contract set under `link-sdk/`. Those files contain no Apple implementation code; they only let a modern linker author the historical install names that Mosaic resolves at runtime.

The output is `build/MosaicNotes.app/MosaicNotes`, a real `Mach-O executable arm_v7` bundle with no storyboard, resources or third-party runtime dependencies.

## Deterministic self-test

Pass `--self-test` as a guest argument when running the bundle through `mosaic-run`. The app still launches through `UIApplicationMain`, then creates, edits, serializes and deletes a note and performs the HTTP probe. A successful run returns guest exit code `0`; persistence, collection and networking failures use distinct non-zero codes so CI can identify the failing stage.

This mode is intentionally implemented inside the ARMv7 guest rather than as a host test hook, so it validates `LC_MAIN` argc/argv delivery, Objective-C dispatch, Foundation/VFS path translation and the Legacy32 socket bridge end-to-end.

## Dependency/ABI analysis

Analyze the resulting app with the standalone MosaicToolchain checkout so closure and ABI work is content-addressed and reusable across iterations. `MosaicNotes` should be treated as a regression corpus: when Mosaic gains a compatibility contract, the next analysis/run should advance to the next genuine gap rather than requiring app-specific patches.

## Network behavior

The app remains fully usable offline. `Network Test` and the editor's `HTTP` action issue a small HTTP/1.0 request to `example.com`; this is intentionally simple so DNS, sockets and byte I/O can be distinguished from higher-level Foundation networking failures.
