# Installing foreign apps on Windows

`mosaic-install` makes packages from other platforms install like native
Windows applications: double click the download, and the app appears in the
Start menu and in **Settings > Apps > Installed apps**, with its own icon and
uninstaller. No administrator rights are needed; everything is per user.

## Supported packages

Formats are recognised by content, not by extension.

| Package | Example | How it is unpacked |
|---|---|---|
| Apple XIP (`.xip`) | Xcode | XAR `Content` member, pbzx/xz CPIO stream (`AppleArchiveUnpacker::unpackXip`) |
| Flat installer package (`.pkg`) | Most app installers | XAR `Payload` member, pbzx CPIO (`unpackPackagePayload`); legacy gzip payloads are reported as unsupported |
| Disk image (`.dmg`) | Drag-to-Applications apps | UDIF (zlib/bzip2) or raw HFS+/HFSX/APFS (`AppleDiskUnpacker`) |
| Application bundle (`*.app` folder) | An already unpacked app | Copied as is |

Every `.app` found in the package is installed. Helper apps nested inside an
application bundle are not installed separately.

## One-time setup

Build `mosaic-install` and `mosaic-run` (the runner must be built with
`MOSAIC_ENABLE_ARM64_DBT=ON` to execute ARM64 guests on x86-64), then register
the file associations from your own terminal:

```powershell
build-win-full\tools\mosaic-install\mosaic-install.exe --register
```

`.xip` normally has no other handler, so double clicking it installs with
Mosaic. If another program already owns `.dmg` or `.pkg`, that default is kept
and Mosaic is added to **Open with** and to the context menu as
**Install with Mosaic**. `*.app` folders get the same context-menu entry.
`--unregister` removes everything `--register` added.

The build copies the runtime DLLs it needs (bzip2, zlib, sqlite3) next to both
executables, so they also start from Explorer and Start menu shortcuts.

## What an install does

1. Detects the format and extracts into `<library>\Staging\<unique>`.
2. Validates each bundle's `Info.plist` (identifier, executable).
3. Moves the bundle into `<library>\Applications\<Name>.app`. A reinstall with
   the same bundle identifier replaces the previous version.
4. Converts the bundle's `.icns` into `<library>\Icons\<bundle-id>.ico`.
5. Writes `<library>\Receipts\<bundle-id>.receipt`.
6. On Windows: creates `Start menu\Programs\Mosaic\<Name>.lnk` and an
   uninstall entry under
   `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\Mosaic.<bundle-id>`.

The library is `%LOCALAPPDATA%\Mosaic` by default; `MOSAIC_HOME` or `--root`
override it. A failed install leaves nothing behind except the cleaned
staging folder.

Start menu entries run `mosaic-install --launch <bundle-id>`, which starts
`mosaic-run --execute <bundle>`. The runner is found through `MOSAIC_RUN`,
`<library>\runner.path` (set with `--set-runner`), next to `mosaic-install`,
or in the sibling `mosaic-run` build directory.

## Command reference

```text
mosaic-install [--root DIR] [--quiet] [--desktop-shortcut] [--no-shell] <command>

  <package> | --install <package>   install (what a double click runs)
  --detect <package>                print xip | pkg | dmg | app
  --list                            installed apps
  --launch <bundle-id> [args...]    start an installed app
  --uninstall <bundle-id>           remove app, icon, receipt, shortcuts
  --set-runner <mosaic-run>         pin the runner used by --launch
  --register | --unregister         per-user file associations (Windows)
```

`--no-shell` installs into the library without Start menu or registry
changes; tests and CI use it.

## Current limits

- Installing is not the same as running: whether an app starts depends on
  the Mosaic runtime's coverage for it (see `docs/compatibility-workflow.md`).
- Start menu launches open a console window that shows the runtime log.
- `.ipa` and `.zip` archives, gzip `.pkg` payloads and LZFSE (`pbze`/`pbz4`)
  streams are not decoded yet.
- Icons only come from PNG representations in `.icns`; apps that ship their
  icon only in `Assets.car` get the default Mosaic icon.
