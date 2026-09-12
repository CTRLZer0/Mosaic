# Explicit guest, desktop, phone, and shared UI sources.
list(APPEND MOSAIC_MOBILE_HOST_SOURCES
    src/ui/themes/core/MosaicPresentationTheme.mm
    src/ui/themes/core/MosaicPresentationThemeRegistry.mm
    src/ui/themes/core/MosaicPresentationRoutingCoordinator.mm
    src/ui/themes/core/MosaicBuiltinPresentationThemes.mm
    src/ui/themes/apple/MosaicApplePresentationTheme.mm

    src/ui/guest/console/MosaicGuestConsoleController.mm
    src/ui/guest/console/MosaicGuestConsoleController+LiveConsole.mm
    src/ui/guest/console/MosaicGuestConsoleController+Lifecycle.mm
    src/ui/guest/console/MosaicGuestConsoleController+MenuBridge.mm
    src/ui/guest/console/MosaicGuestConsoleController+RemoteInput.mm
    src/ui/guest/console/MosaicGuestConsoleController+QtBridge.mm
    src/ui/guest/console/MosaicGuestConsoleController+QtWindows.mm
    src/ui/guest/console/MosaicGuestConsoleController+WindowSurfaceAdapter.mm

    src/ui/shared/controls/MosaicOptionPickerController.mm
    src/ui/shared/controls/MosaicKeyboardAccessoryView.mm
    src/ui/shared/clipboard/MosaicClipboardHistory.mm
    src/ui/shared/commands/MosaicCommandPaletteController.mm
    src/ui/shared/activity/MosaicActivityCenter.mm
    src/ui/shared/appearance/MosaicAppleDesignTokens.mm
    src/ui/shared/appearance/MosaicVisualRole.mm
    src/ui/shared/grid/MosaicGridController.mm
    src/ui/shared/grid/MosaicGridController+DesktopChrome.mm
    src/ui/shared/grid/MosaicGridController+ShortcutRouting.mm
    src/ui/shared/shortcuts/MosaicHomeShortcut.mm
    src/ui/shared/shortcuts/MosaicShortcutController.mm

    src/ui/desktop/appearance/MosaicDesktopAppearance.mm
    src/ui/desktop/appearance/MosaicDefaultWallpaperView.mm
    src/ui/desktop/layout/MosaicDesktopLayoutStore.mm
    src/ui/desktop/layout/MosaicDesktopIconGridView.mm
    src/ui/desktop/layout/MosaicDesktopCustomizeController.mm
    src/ui/desktop/windowing/MosaicDesktopWindowView.mm
    src/ui/desktop/windowing/MosaicDesktopWindowView+WorkspaceState.mm
    src/ui/desktop/windowing/MosaicDesktopWindowView+MacChrome.mm
    src/ui/desktop/windowing/MosaicFullscreenGestureCoordinator.mm
    src/ui/desktop/windowing/MosaicWorkspaceCoordinator.mm
    src/ui/desktop/windowing/MosaicWorkspaceCoordinator+FullscreenSpaces.mm
    src/ui/desktop/windowing/MosaicWorkspaceCoordinator+AnimatedPaging.mm
    src/ui/desktop/windowing/MosaicExternalDisplayCoordinator.mm
    src/ui/desktop/launch/MosaicDesktopGuestLaunchCoordinator.mm
    src/ui/desktop/shell/MosaicDesktopController+GuestLifecycle.mm
    src/ui/desktop/shell/MosaicDesktopSystemWindowLifecycle.mm
    src/ui/desktop/shell/MosaicDesktopController+DockVisibility.mm
    src/ui/desktop/shell/MosaicDesktopController.mm
    src/ui/desktop/shell/MosaicDesktopExperienceController.mm
    src/ui/desktop/shell/MosaicDesktopExperienceController+SystemApps.mm
    src/ui/desktop/dock/MosaicDesktopDockView.mm
    src/ui/desktop/dock/MosaicDesktopDockView+VisibilityMenu.mm
    src/ui/desktop/scene/MosaicSceneDesktopExperienceController.mm
    src/ui/desktop/scene/MosaicSceneDesktopExperienceController+NativeFullscreen.mm

    src/ui/phone/files/MosaicPhoneFilesController.mm
    src/ui/phone/home/MosaicPhoneHomeStore.mm
    src/ui/phone/home/MosaicPhoneHomeEditorController.mm
    src/ui/phone/external-control/MosaicPhoneExternalControlController.mm
    src/ui/phone/shell/MosaicPhoneController.mm
    src/ui/phone/shell/MosaicPhoneController+GuestLifecycle.mm
    src/ui/phone/shell/MosaicPhoneExperienceController.mm
    src/ui/phone/scene/MosaicScenePhoneExperienceController.mm
)
