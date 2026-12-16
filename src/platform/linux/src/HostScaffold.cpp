/*
 * Mosaic - dormant Linux host-boundary scaffold manifest.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/platform/linux/HostScaffold.h>

namespace mosaic::platform::linux_host {
namespace {

const HostScaffoldManifest kManifest{
    false,
    "dormant: Linux host scaffold only; no Linux runtime, GUI or Darwin substrate is implemented",
    {{
        {HostFacility::VirtualMemory, ScaffoldState::Dormant, false,
         "mmap/mprotect with an explicit W^X refusal policy",
         "Guest loader/executable memory already calls mosaic::platform::Memory and inherits its "
         "POSIX branch."},
        {HostFacility::ProcessLifecycle, ScaffoldState::Dormant, false,
         "fork/exec and waitpid or a Mosaic child-process substrate",
         "Process spawn/exit semantics still contain direct host branches in src/process and "
         "src/runtime."},
        {HostFacility::ThreadsAndTls, ScaffoldState::Dormant, false, "pthread threads and TLS keys",
         "Guest TLV uses pthread directly in src/runtime/src/ThreadLocalVariables.cpp on aarch64."},
        {HostFacility::SignalsAndExceptions, ScaffoldState::Dormant, false,
         "signalfd or rt_sigaction translation",
         "No Linux signal or exception translation contract exists."},
        {HostFacility::Clocks, ScaffoldState::Dormant, false,
         "clock_gettime-based monotonic and wall clocks",
         "No shared clock contract; modules call host chrono APIs directly."},
        {HostFacility::FilesystemBacking, ScaffoldState::Dormant, false,
         "openat/statx/fsync filesystem backing",
         "Core, VFS, diagnostics and process modules currently call POSIX/Win32 file APIs "
         "directly."},
        {HostFacility::DynamicLinking, ScaffoldState::Dormant, false,
         "dlopen/dlsym with loader isolation policy",
         "DynamicLoader already uses POSIX dlfcn, but guest dynamic loading still has host "
         "branches in runtime."},
        {HostFacility::EnvironmentAndPaths, ScaffoldState::Dormant, false,
         "environ and identity Darwin-to-host path policy",
         "Environment/Path contracts exist; hostFilesystemPath is identity on POSIX and VFS has a "
         "Windows-only codec."},
        {HostFacility::WindowPresentation, ScaffoldState::Dormant, false,
         "Wayland wl_surface first, optional X11 fallback",
         "AppKit falls back to HeadlessWindowPresenter outside Apple/Windows; no Linux window "
         "contract exists."},
        {HostFacility::InputNormalization, ScaffoldState::Dormant, false,
         "Wayland/X11 keyboard, pointer and touch event collection",
         "The input model is host-neutral, but no Linux event collection backend exists."},
        {HostFacility::ClipboardAndDisplay, ScaffoldState::Dormant, false,
         "Wayland/X11 clipboard and display enumeration",
         "Reserved; no Linux clipboard or display capability contract exists."},
        {HostFacility::GraphicsPresentation, ScaffoldState::Dormant, false,
         "EGL/OpenGL context and presentation surface",
         "GraphicsBridge reports all backends unavailable on non-Apple/non-Windows hosts."},
        {HostFacility::AudioOutput, ScaffoldState::Dormant, false,
         "PipeWire/PulseAudio or ALSA PCM sink with explicit failure",
         "Linux currently falls into NullAudioOutputSink; replace or fail closed before claiming "
         "audio output."},
        {HostFacility::SocketsAndPolling, ScaffoldState::Dormant, false,
         "epoll/poll and POSIX socket primitives",
         "NetworkPolicy and guest socket paths use direct sys/socket APIs; no polling host "
         "contract exists."},
        {HostFacility::LocalIpc, ScaffoldState::Dormant, false,
         "Unix-domain sockets or a dedicated XPC transport substrate",
         "DarwinCompatStubs provides loader-safe Mach/XPC failures only; no real Linux IPC "
         "substrate exists."},
    }},
};

} // namespace

const HostScaffoldManifest& hostScaffoldManifest() noexcept {
    return kManifest;
}

bool facilityImplemented(HostFacility facility) noexcept {
    const auto* entry = findFacility(facility);
    return entry != nullptr && entry->state == ScaffoldState::Implemented && entry->hostAvailable;
}

const HostFacilityScaffold* findFacility(HostFacility facility) noexcept {
    if (facility == HostFacility::Count)
        return nullptr;
    const auto index = static_cast<size_t>(facility);
    const auto& facilities = hostScaffoldManifest().facilities;
    if (index >= facilities.size())
        return nullptr;
    const auto& entry = facilities[index];
    return entry.facility == facility ? &entry : nullptr;
}

std::string_view facilityName(HostFacility facility) noexcept {
    switch (facility) {
    case HostFacility::VirtualMemory:
        return "virtual-memory";
    case HostFacility::ProcessLifecycle:
        return "process-lifecycle";
    case HostFacility::ThreadsAndTls:
        return "threads-and-tls";
    case HostFacility::SignalsAndExceptions:
        return "signals-and-exceptions";
    case HostFacility::Clocks:
        return "clocks";
    case HostFacility::FilesystemBacking:
        return "filesystem-backing";
    case HostFacility::DynamicLinking:
        return "dynamic-linking";
    case HostFacility::EnvironmentAndPaths:
        return "environment-and-paths";
    case HostFacility::WindowPresentation:
        return "window-presentation";
    case HostFacility::InputNormalization:
        return "input-normalization";
    case HostFacility::ClipboardAndDisplay:
        return "clipboard-and-display";
    case HostFacility::GraphicsPresentation:
        return "graphics-presentation";
    case HostFacility::AudioOutput:
        return "audio-output";
    case HostFacility::SocketsAndPolling:
        return "sockets-and-polling";
    case HostFacility::LocalIpc:
        return "local-ipc";
    case HostFacility::Count:
        return "count";
    }
    return "unknown";
}

} // namespace mosaic::platform::linux_host
