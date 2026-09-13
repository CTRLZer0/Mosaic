# Windows host scaffold

Status: **dormant**.

Windows is planned only after the Linux host validates that Mosaic's guest runtime can remain truly host-agnostic.

The Windows backend should implement the same host contracts proven by iOS and Linux rather than introducing Win32/NT conditionals throughout guest-facing modules.

Expected areas of work include:

- NT virtual-memory and executable-memory handling;
- Win32/NT process and thread integration;
- SEH/exception translation for Darwin-style guest behavior;
- file-descriptor/handle and path translation;
- socket and local IPC integration;
- Win32 window creation and compositor/presentation surfaces;
- keyboard, pointer, clipboard and display integration;
- D3D12/Vulkan/OpenGL presentation choices;
- audio integration such as WASAPI;
- packaging and application registration.

The first Windows milestone should mirror the proven Linux CLI fixtures before any GUI work starts.

Do not add active Windows dependencies or compatibility claims while this directory remains scaffold-only.

See `docs/MULTIPLATFORM_HOST_ROADMAP.md`.
