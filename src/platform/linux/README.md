# Linux host scaffold

Status: **dormant**.

Linux is the planned first non-Apple Mosaic host once the mobile runtime reaches the maturity gate documented in `docs/MULTIPLATFORM_HOST_ROADMAP.md`.

Initial implementation order when work resumes:

1. command-line host only;
2. same-architecture Mach-O execution through the existing Mosaic loader;
3. minimal Darwin/libSystem substrate;
4. Objective-C and Foundation fixtures;
5. Wayland window/surface backend, with X11 fallback only if useful;
6. input, clipboard and display integration;
7. OpenGL/Qt application coverage;
8. packaging and CI;
9. cross-architecture DBT/AOT after native-architecture paths are stable.

Likely host facilities include Linux `mmap`/memory protection, pthreads, signals, sockets, epoll/poll-style waiting, filesystem backing, Wayland/X11, Vulkan/OpenGL and PipeWire or another suitable audio integration. Exact dependencies must be selected only when implementation begins.

Do not add active Linux dependencies or compatibility claims while this directory remains scaffold-only.
