# Terminal example

`Terminal.app` is a small macOS AppKit guest used to exercise Mosaic's virtual
CLI end to end. It deliberately calls the standard C `popen()`/`pclose()` API:
on macOS those calls use the native shell, while inside Mosaic they resolve
through `MSys` to `mosaic::process::CommandRuntime`.

The app supports arbitrary commands from the current virtual CLI surface plus
three terminal-local helpers: `help`, `history`, and `clear`.

Inside Mosaic the guest publishes lightweight `terminalOutput` and
`terminalInput` descriptors. The iOS host renders them with native UIKit
controls, so tapping the input field opens the iPad software keyboard. Text is
sent back through the same normalized guest-input stream used by AppKit/GLFW,
which keeps the example on the real guest execution path rather than calling
the command runtime from the mobile UI.

Useful smoke commands:

```sh
pwd
ls -la
uname -a
id
echo hello | wc -c
printf 'c\na\nb\n' | sort
mkdir -p demo && echo Mosaic > demo/test.txt && cat demo/test.txt
```
