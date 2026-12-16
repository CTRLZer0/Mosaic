# Explicit packaging, library, compatibility, filesystem, and store sources.
list(APPEND MOSAIC_MOBILE_HOST_SOURCES
    src/packaging/archive/MosaicZip.mm
    src/packaging/archive/MosaicDiskImage.mm
    src/packaging/archive/MosaicXar.mm
    src/packaging/archive/MosaicPayload.mm
    src/packaging/archive/MosaicPackage.mm
    src/packaging/archive/MosaicXIP.mm
    src/packaging/macho/MosaicMachO.mm
    src/packaging/macho/MosaicNativeEmbeddedMachO.mm
    src/packaging/signing/MosaicSigner.mm
    src/packaging/signing/MosaicProvisioningProfile.mm
    src/packaging/signing/MosaicCertificate.mm

    src/library/core/MosaicLibrary.mm
    src/library/core/MosaicLibraryInstall.m
    src/library/storage/MosaicCompactStorage.mm
    src/library/sources/MosaicSourceManagementController.mm
    src/library/ui/MosaicAppDetailSheet.mm

    src/security/MosaicSandboxPermissions.mm
    src/security/MosaicSandboxPermissionBroker.mm

    src/compatibility/resources/MosaicCompatibilityResourceSync.mm
    src/compatibility/doctor/MosaicCompatibilityDoctor.mm
    src/compatibility/doctor/MosaicCompatibilityDoctorPickerController.mm

    src/filesystem/core/MosaicVirtualFileSystem.mm
    src/filesystem/core/MosaicVirtualFileSystem+Creation.mm
    src/filesystem/ui/MosaicVFSDestinationPickerController.mm
    src/filesystem/ui/MosaicVFSFilePickerController.mm
    src/filesystem/ui/MosaicSystemFilesController.mm
    src/filesystem/ui/MosaicSystemFilesController+Enhancements.mm

    src/store/core/MosaicStoreClient.mm
    src/store/ui/MosaicStoreAppDetailController.mm
    src/store/ui/MosaicStoreVisualPolish.mm
    src/store/ui/MosaicStoreController.mm
)
