add_executable(mosaic_smoke_test smoke_test.cpp)

target_link_libraries(mosaic_smoke_test PRIVATE
    mosaic::core
    mosaic::loader
    mosaic::routing
    mosaic::objc
    mosaic::foundation
    mosaic::appkit
    mosaic::nib
    mosaic::vfs
    mosaic::process
    mosaic::xpc
    mosaic::launchservices
    mosaic::input
    mosaic::graphics
    mosaic::media
    mosaic::exec)

if(MOSAIC_BUILD_DBT)
    target_link_libraries(mosaic_smoke_test PRIVATE mosaic::dbt)
    target_compile_definitions(mosaic_smoke_test PRIVATE MOSAIC_WITH_DBT=1)
endif()

if(APPLE)
    add_executable(mosaic_mobile_library_install_test
        mobile_library_install_test.mm
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/src/library/core/MosaicLibraryInstall.m"
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/src/library/storage/MosaicCompactStorage.mm")
    target_include_directories(mosaic_mobile_library_install_test PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/library/core"
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/library/storage")
    mosaic_enable_warnings(mosaic_mobile_library_install_test)
    target_compile_options(mosaic_mobile_library_install_test PRIVATE
        "$<$<COMPILE_LANGUAGE:OBJC,OBJCXX>:-fobjc-arc;-Wno-gnu-conditional-omitted-operand;-Wno-unused-parameter>"
        -UNDEBUG)
    target_link_libraries(mosaic_mobile_library_install_test PRIVATE
        mosaic::process
        "-framework Foundation")
    add_test(NAME mobile_library_install_contracts COMMAND mosaic_mobile_library_install_test)
    set_tests_properties(mobile_library_install_contracts PROPERTIES
        LABELS "library;mobile;regression;unit;host")

    add_executable(mosaic_spawn_compat_limits_test spawn_compat_limits_test.c)
    target_include_directories(mosaic_spawn_compat_limits_test PRIVATE
        "${PROJECT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/src/process/include")
    target_compile_options(mosaic_spawn_compat_limits_test PRIVATE -UNDEBUG)
    add_test(NAME spawn_compat_input_limit_contracts COMMAND mosaic_spawn_compat_limits_test)
    set_tests_properties(spawn_compat_input_limit_contracts PROPERTIES
        LABELS "security;process;spawn;unit;host")

    add_executable(mosaic_win32_provider_memory_security_test
        win32_provider_memory_security_test.cpp)
    target_include_directories(mosaic_win32_provider_memory_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/src/core/include"
        "${PROJECT_SOURCE_DIR}/src/exec/include"
        "${PROJECT_SOURCE_DIR}/src/runtime/include")
    target_compile_options(mosaic_win32_provider_memory_security_test PRIVATE -UNDEBUG)
    target_link_libraries(mosaic_win32_provider_memory_security_test PRIVATE mosaic::core)
    add_test(NAME win32_provider_memory_security_contracts
        COMMAND mosaic_win32_provider_memory_security_test)
    set_tests_properties(win32_provider_memory_security_contracts PROPERTIES
        LABELS "security;runtime;windows;unit;host")

    add_executable(mosaic_win32_opengl_guest_policy_security_test
        win32_opengl_guest_policy_security_test.cpp
        "${PROJECT_SOURCE_DIR}/src/runtime/src/windows/Win32OpenGLGuestPolicy.cpp")
    target_include_directories(mosaic_win32_opengl_guest_policy_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/src/core/include"
        "${PROJECT_SOURCE_DIR}/src/exec/include"
        "${PROJECT_SOURCE_DIR}/src/runtime/include"
        "${PROJECT_SOURCE_DIR}/src/runtime/src/windows")
    target_compile_definitions(mosaic_win32_opengl_guest_policy_security_test PRIVATE
        MOSAIC_TEST_WIN32_OPENGL_POLICY=1 MOSAIC_TEST_WIN32_PROVIDER_MEMORY=1)
    target_compile_options(mosaic_win32_opengl_guest_policy_security_test PRIVATE -UNDEBUG)
    target_link_libraries(mosaic_win32_opengl_guest_policy_security_test PRIVATE mosaic::core)
    add_test(NAME win32_opengl_guest_policy_security_contracts
        COMMAND mosaic_win32_opengl_guest_policy_security_test)
    set_tests_properties(win32_opengl_guest_policy_security_contracts PROPERTIES
        LABELS "security;runtime;graphics;windows;unit;host")

    add_executable(mosaic_mobile_macho_inspection_test mobile_macho_inspection_test.cpp)
    target_include_directories(mosaic_mobile_macho_inspection_test PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include")
    target_compile_options(mosaic_mobile_macho_inspection_test PRIVATE -UNDEBUG)
    add_test(NAME mobile_macho_inspection_security_contracts
        COMMAND mosaic_mobile_macho_inspection_test)
    set_tests_properties(mobile_macho_inspection_security_contracts PROPERTIES
        LABELS "security;loader;mobile;unit;host")

    add_executable(mosaic_provisioning_profile_security_test
        provisioning_profile_security_test.mm
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/src/packaging/signing/MosaicProvisioningProfile.mm")
    target_include_directories(mosaic_provisioning_profile_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/packaging/signing")
    target_compile_options(mosaic_provisioning_profile_security_test PRIVATE -fobjc-arc -UNDEBUG)
    target_link_libraries(mosaic_provisioning_profile_security_test PRIVATE
        "-framework Foundation" "-framework Security")
    add_test(NAME provisioning_profile_security_contracts
        COMMAND mosaic_provisioning_profile_security_test)
    set_tests_properties(provisioning_profile_security_contracts PROPERTIES
        LABELS "security;signing;mobile;unit;host")

    add_executable(mosaic_guest_dependency_anchor_test guest_dependency_anchor_test.mm
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/src/packaging/macho/MosaicMachO.mm")
    target_include_directories(mosaic_guest_dependency_anchor_test PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/packaging/macho")
    target_compile_options(mosaic_guest_dependency_anchor_test PRIVATE -fobjc-arc -UNDEBUG)
    target_link_libraries(mosaic_guest_dependency_anchor_test PRIVATE mosaic::compatibility "-framework Foundation")
    add_test(NAME guest_dependency_anchor_contracts COMMAND mosaic_guest_dependency_anchor_test)
    set_tests_properties(guest_dependency_anchor_contracts PROPERTIES LABELS "loader;compatibility;unit;host")

    add_executable(mosaic_mobile_macho_security_test mobile_macho_security_test.mm
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/src/packaging/macho/MosaicMachO.mm")
    target_include_directories(mosaic_mobile_macho_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/packaging/macho")
    target_compile_options(mosaic_mobile_macho_security_test PRIVATE -fobjc-arc -UNDEBUG)
    target_link_libraries(mosaic_mobile_macho_security_test PRIVATE mosaic::compatibility "-framework Foundation")
    add_test(NAME mobile_macho_security_contracts COMMAND mosaic_mobile_macho_security_test)
    set_tests_properties(mobile_macho_security_contracts PROPERTIES LABELS "security;loader;mobile;unit;host")

    add_executable(mosaic_opengl_shader_source_security_test
        opengl_shader_source_security_test.m
        "${PROJECT_SOURCE_DIR}/src/compatibility/shims/ios/graphics/MosaicOpenGLCompat.m")
    target_compile_options(mosaic_opengl_shader_source_security_test PRIVATE -fobjc-arc -UNDEBUG)
    target_link_libraries(mosaic_opengl_shader_source_security_test PRIVATE "-framework Foundation")
    add_test(NAME opengl_shader_source_security_contracts
        COMMAND mosaic_opengl_shader_source_security_test)
    set_tests_properties(opengl_shader_source_security_contracts PROPERTIES
        LABELS "security;graphics;opengl;unit;host")

    add_executable(mosaic_mobile_control_plane_test mobile_control_plane_test.mm)
    target_include_directories(mosaic_mobile_control_plane_test PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/runtime/runner")
    target_compile_options(mosaic_mobile_control_plane_test PRIVATE -fobjc-arc -UNDEBUG)
    target_link_libraries(mosaic_mobile_control_plane_test PRIVATE "-framework Foundation")
    add_test(NAME mobile_control_plane_security_contracts COMMAND mosaic_mobile_control_plane_test)
    set_tests_properties(mobile_control_plane_security_contracts PROPERTIES LABELS "security;mobile;unit;host")

    add_executable(mosaic_mobile_zip_security_test mobile_zip_security_test.mm
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/src/packaging/archive/MosaicZip.mm")
    target_include_directories(mosaic_mobile_zip_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/packaging/archive"
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/localization")
    target_compile_options(mosaic_mobile_zip_security_test PRIVATE -fobjc-arc -UNDEBUG)
    target_link_libraries(mosaic_mobile_zip_security_test PRIVATE "-framework Foundation" z)
    add_test(NAME mobile_zip_security_contracts COMMAND mosaic_mobile_zip_security_test)
    set_tests_properties(mobile_zip_security_contracts PROPERTIES LABELS "security;packaging;mobile;unit;host")

    add_executable(mosaic_mobile_archive_extraction_security_test
        mobile_archive_extraction_security_test.mm
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/src/packaging/archive/MosaicXar.mm"
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/src/packaging/archive/MosaicPayload.mm")
    target_include_directories(mosaic_mobile_archive_extraction_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/mobile-host/include/packaging/archive")
    target_compile_options(mosaic_mobile_archive_extraction_security_test PRIVATE -fobjc-arc -UNDEBUG)
    target_link_libraries(mosaic_mobile_archive_extraction_security_test PRIVATE
        "-framework Foundation" compression z)
    add_test(NAME mobile_archive_extraction_security_contracts
        COMMAND mosaic_mobile_archive_extraction_security_test)
    set_tests_properties(mobile_archive_extraction_security_contracts PROPERTIES
        LABELS "security;packaging;mobile;unit;host")
    add_executable(mosaic_path_compat_toctou_security_test
        path_compat_toctou_security_test.c
        "${PROJECT_SOURCE_DIR}/src/compatibility/shims/ios/system/MosaicPathTranslation.c"
        "${PROJECT_SOURCE_DIR}/src/compatibility/shims/ios/system/MosaicPathCompat.c")
    target_include_directories(mosaic_path_compat_toctou_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}/src/compatibility/shims/ios/system")
    target_compile_definitions(mosaic_path_compat_toctou_security_test PRIVATE
        MOSAIC_PATH_COMPAT_TESTING=1)
    add_test(NAME path_compat_split_root_slashes_contract
        COMMAND mosaic_path_compat_toctou_security_test split-root-slashes)
    add_test(NAME path_compat_toctou_read_contract
        COMMAND mosaic_path_compat_toctou_security_test read)
    add_test(NAME path_compat_toctou_write_contract
        COMMAND mosaic_path_compat_toctou_security_test write)
    add_test(NAME path_compat_toctou_openat_read_contract
        COMMAND mosaic_path_compat_toctou_security_test openat-read)
    add_test(NAME path_compat_toctou_openat_write_contract
        COMMAND mosaic_path_compat_toctou_security_test openat-write)
    add_test(NAME path_compat_toctou_openat_create_contract
        COMMAND mosaic_path_compat_toctou_security_test openat-create)
    add_test(NAME path_compat_toctou_fread_contract
        COMMAND mosaic_path_compat_toctou_security_test fread)
    add_test(NAME path_compat_toctou_fwrite_contract
        COMMAND mosaic_path_compat_toctou_security_test fwrite)
    add_test(NAME path_compat_toctou_truncate_contract
        COMMAND mosaic_path_compat_toctou_security_test truncate)
    add_test(NAME path_compat_toctou_create_contract
        COMMAND mosaic_path_compat_toctou_security_test create)
    add_test(NAME path_compat_toctou_unlink_contract
        COMMAND mosaic_path_compat_toctou_security_test unlink)
    add_test(NAME path_compat_toctou_mkdir_contract
        COMMAND mosaic_path_compat_toctou_security_test mkdir)
    add_test(NAME path_compat_toctou_rmdir_contract
        COMMAND mosaic_path_compat_toctou_security_test rmdir)
    add_test(NAME path_compat_toctou_rename_contract
        COMMAND mosaic_path_compat_toctou_security_test rename)
    add_test(NAME path_compat_toctou_unlinkat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test unlinkat-absolute)
    add_test(NAME path_compat_toctou_mkdirat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test mkdirat-absolute)
    add_test(NAME path_compat_toctou_renameat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test renameat-absolute)
    add_test(NAME path_compat_toctou_link_contract
        COMMAND mosaic_path_compat_toctou_security_test link)
    add_test(NAME path_compat_toctou_symlink_contract
        COMMAND mosaic_path_compat_toctou_security_test symlink)
    add_test(NAME path_compat_toctou_linkat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test linkat-absolute)
    add_test(NAME path_compat_toctou_symlinkat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test symlinkat-absolute)
    add_test(NAME path_compat_toctou_chmod_contract
        COMMAND mosaic_path_compat_toctou_security_test chmod)
    add_test(NAME path_compat_toctou_fchmodat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test fchmodat-absolute)
    add_test(NAME path_compat_toctou_utimensat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test utimensat-absolute)
    add_test(NAME path_compat_toctou_mkfifoat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test mkfifoat-absolute)
    add_test(NAME path_compat_toctou_fchownat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test fchownat-absolute)
    add_test(NAME path_compat_toctou_utimes_contract
        COMMAND mosaic_path_compat_toctou_security_test utimes)
    add_test(NAME path_compat_toctou_lutimes_contract
        COMMAND mosaic_path_compat_toctou_security_test lutimes)
    add_test(NAME path_compat_toctou_setattrlist_contract
        COMMAND mosaic_path_compat_toctou_security_test setattrlist)
    add_test(NAME path_compat_toctou_chdir_contract
        COMMAND mosaic_path_compat_toctou_security_test chdir)
    add_test(NAME path_compat_toctou_stat_contract
        COMMAND mosaic_path_compat_toctou_security_test stat)
    add_test(NAME path_compat_toctou_lstat_contract
        COMMAND mosaic_path_compat_toctou_security_test lstat)
    add_test(NAME path_compat_toctou_realpath_contract
        COMMAND mosaic_path_compat_toctou_security_test realpath)
    add_test(NAME path_compat_toctou_getattrlist_contract
        COMMAND mosaic_path_compat_toctou_security_test getattrlist)
    add_test(NAME path_compat_toctou_getattrlistat_absolute_contract
        COMMAND mosaic_path_compat_toctou_security_test getattrlistat-absolute)
    set_tests_properties(
        path_compat_toctou_read_contract
        path_compat_toctou_write_contract
        path_compat_toctou_openat_read_contract
        path_compat_toctou_openat_write_contract
        path_compat_toctou_openat_create_contract
        path_compat_toctou_fread_contract
        path_compat_toctou_fwrite_contract
        path_compat_toctou_truncate_contract
        path_compat_toctou_create_contract
        path_compat_toctou_unlink_contract
        path_compat_toctou_mkdir_contract
        path_compat_toctou_rmdir_contract
        path_compat_toctou_rename_contract
        path_compat_toctou_unlinkat_absolute_contract
        path_compat_toctou_mkdirat_absolute_contract
        path_compat_toctou_renameat_absolute_contract
        path_compat_toctou_link_contract
        path_compat_toctou_symlink_contract
        path_compat_toctou_linkat_absolute_contract
        path_compat_toctou_symlinkat_absolute_contract
        path_compat_toctou_chmod_contract
        path_compat_toctou_fchmodat_absolute_contract
        path_compat_toctou_utimensat_absolute_contract
        path_compat_toctou_mkfifoat_absolute_contract
        path_compat_toctou_fchownat_absolute_contract
        path_compat_toctou_utimes_contract
        path_compat_toctou_lutimes_contract
        path_compat_toctou_setattrlist_contract
        path_compat_toctou_chdir_contract
        path_compat_toctou_stat_contract
        path_compat_toctou_lstat_contract
        path_compat_toctou_realpath_contract
        path_compat_toctou_getattrlist_contract
        path_compat_toctou_getattrlistat_absolute_contract
        PROPERTIES LABELS "security;sandbox;filesystem;unit;host")

    add_library(mosaic_dlopen_race_safe MODULE dlopen_race_safe.c)
    add_library(mosaic_dlopen_race_evil MODULE dlopen_race_evil.c)
    set_target_properties(mosaic_dlopen_race_safe mosaic_dlopen_race_evil PROPERTIES
        PREFIX "" SUFFIX ".dylib")
    add_executable(mosaic_dlopen_toctou_security_test
        dlopen_toctou_security_test.c
        "${PROJECT_SOURCE_DIR}/src/compatibility/shims/ios/system/MosaicDlopenCompat.c")
    target_include_directories(mosaic_dlopen_toctou_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}/src/compatibility/shims/ios/system")
    target_compile_definitions(mosaic_dlopen_toctou_security_test PRIVATE
        MOSAIC_DLOPEN_COMPAT_TESTING=1)
    add_test(NAME dlopen_toctou_security_contract
        COMMAND mosaic_dlopen_toctou_security_test
            $<TARGET_FILE:mosaic_dlopen_race_safe>
            $<TARGET_FILE:mosaic_dlopen_race_evil>)
    set_tests_properties(dlopen_toctou_security_contract PROPERTIES
        LABELS "security;sandbox;loader;unit;host")

    find_package(LibArchive QUIET)
    if(LibArchive_FOUND)
        add_executable(mosaic_archive_provider_test archive_provider_test.cpp)
        target_link_libraries(mosaic_archive_provider_test PRIVATE mosaic::runtime LibArchive::LibArchive z)
        add_test(NAME unit_archive_provider COMMAND mosaic_archive_provider_test)
    endif()
    add_library(mosaic_generic_tool_lifetime_fixture MODULE generic_tool_lifetime_fixture.c)
    add_executable(mosaic_generic_tool_lifetime_test generic_tool_lifetime_test.cpp)
    target_link_libraries(mosaic_generic_tool_lifetime_test PRIVATE mosaic::runtime)
    add_test(NAME unit_generic_tool_lifetime COMMAND mosaic_generic_tool_lifetime_test
        $<TARGET_FILE:mosaic_generic_tool_lifetime_fixture>)
    set_tests_properties(unit_generic_tool_lifetime PROPERTIES TIMEOUT 30)

    add_library(mosaic_darwin_constructor_context_fixture MODULE
        darwin_constructor_context_fixture.c)
    add_executable(mosaic_darwin_constructor_context_test
        darwin_constructor_context_test.cpp)
    target_include_directories(mosaic_darwin_constructor_context_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/runtime/include)
    add_test(NAME darwin_constructor_context_contracts
        COMMAND mosaic_darwin_constructor_context_test
            $<TARGET_FILE:mosaic_darwin_constructor_context_fixture>)
endif()

add_test(NAME unit_smoke COMMAND mosaic_smoke_test)

add_executable(mosaic_nib_archive_test nib_archive_test.cpp)
target_link_libraries(mosaic_nib_archive_test PRIVATE mosaic::nib)
target_compile_options(mosaic_nib_archive_test PRIVATE -UNDEBUG)
add_test(NAME nib_archive_contracts COMMAND mosaic_nib_archive_test)
set_tests_properties(nib_archive_contracts PROPERTIES LABELS "nib;uikit;unit;host")

add_executable(mosaic_uikit_presenter_test uikit_presenter_test.cpp)
target_link_libraries(mosaic_uikit_presenter_test PRIVATE mosaic::appkit)
target_compile_options(mosaic_uikit_presenter_test PRIVATE -UNDEBUG)
add_test(NAME uikit_presenter_contracts COMMAND mosaic_uikit_presenter_test)
set_tests_properties(uikit_presenter_contracts PROPERTIES LABELS "uikit;presentation;unit")

add_executable(mosaic_framework_router_test framework_router_test.cpp)
target_link_libraries(mosaic_framework_router_test PRIVATE mosaic::routing)
add_test(NAME framework_router_contracts COMMAND mosaic_framework_router_test)

add_executable(mosaic_framework_route_resolver_test framework_route_resolver_test.cpp)
target_link_libraries(mosaic_framework_route_resolver_test PRIVATE mosaic::runtime)
add_test(NAME framework_route_resolver_contracts COMMAND mosaic_framework_route_resolver_test)
set_tests_properties(framework_route_resolver_contracts PROPERTIES LABELS "routing;compatibility;runtime;unit")

add_executable(mosaic_command_runtime_test command_runtime_test.cpp)
target_link_libraries(mosaic_command_runtime_test PRIVATE mosaic::process)
add_test(NAME command_runtime_contracts COMMAND mosaic_command_runtime_test)

add_executable(mosaic_command_broker_test command_broker_test.cpp)
target_link_libraries(mosaic_command_broker_test PRIVATE mosaic::process)
add_test(NAME command_broker_contracts COMMAND mosaic_command_broker_test)

add_executable(mosaic_installer_compatibility_test installer_compatibility_test.cpp)
target_link_libraries(mosaic_installer_compatibility_test PRIVATE mosaic::process)
add_test(NAME installer_compatibility_contracts COMMAND mosaic_installer_compatibility_test)

add_executable(mosaic_shell_provider_delegation_test shell_provider_delegation_test.cpp)
target_link_libraries(mosaic_shell_provider_delegation_test PRIVATE mosaic::process)
add_test(NAME shell_provider_delegation_contracts COMMAND mosaic_shell_provider_delegation_test)

add_executable(mosaic_installed_command_test installed_command_test.cpp)
target_link_libraries(mosaic_installed_command_test PRIVATE mosaic::process)
add_test(NAME installed_command_contracts COMMAND mosaic_installed_command_test)

add_executable(mosaic_runtime_adapter_test runtime_adapter_test.cpp)
target_link_libraries(mosaic_runtime_adapter_test PRIVATE mosaic::process)
add_test(NAME runtime_adapter_contracts COMMAND mosaic_runtime_adapter_test)

add_executable(mosaic_platform_crypto_test platform_crypto_test.cpp)
target_link_libraries(mosaic_platform_crypto_test PRIVATE mosaic::platform)
add_test(NAME platform_crypto_contracts COMMAND mosaic_platform_crypto_test)
set_tests_properties(platform_crypto_contracts PROPERTIES LABELS "security;platform;crypto;unit;host")

add_executable(mosaic_platform_dynamic_loader_test platform_dynamic_loader_test.cpp)
target_link_libraries(mosaic_platform_dynamic_loader_test PRIVATE mosaic::platform)
add_test(NAME platform_dynamic_loader_contracts COMMAND mosaic_platform_dynamic_loader_test)
set_tests_properties(platform_dynamic_loader_contracts PROPERTIES
    LABELS "security;platform;loader;unit;host")

add_executable(mosaic_platform_host_contracts_test platform_host_contracts_test.cpp)
target_link_libraries(mosaic_platform_host_contracts_test PRIVATE mosaic::platform)
mosaic_enable_warnings(mosaic_platform_host_contracts_test)
add_test(NAME platform_host_contracts COMMAND mosaic_platform_host_contracts_test)
set_tests_properties(platform_host_contracts PROPERTIES
    LABELS "platform;host-boundary;unit;host")

# The Linux host scaffold stays dormant, but its manifest contract is pure C++
# and can be verified on every host without enabling any Linux build target.
add_executable(mosaic_platform_linux_scaffold_test
    platform_linux_scaffold_test.cpp
    "${PROJECT_SOURCE_DIR}/src/platform/linux/src/HostScaffold.cpp")
target_include_directories(mosaic_platform_linux_scaffold_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src/platform/linux/include")
mosaic_enable_warnings(mosaic_platform_linux_scaffold_test)
add_test(NAME platform_linux_scaffold_contracts COMMAND mosaic_platform_linux_scaffold_test)
set_tests_properties(platform_linux_scaffold_contracts PROPERTIES
    LABELS "platform;linux;scaffold;unit;host")

add_executable(mosaic_process_transport_test process_transport_test.cpp)
target_link_libraries(mosaic_process_transport_test PRIVATE mosaic::process)
add_test(NAME process_transport_contracts COMMAND mosaic_process_transport_test)

add_executable(mosaic_userland_runtime_test userland_runtime_test.cpp)
target_link_libraries(mosaic_userland_runtime_test PRIVATE mosaic::runtime)
add_test(NAME userland_runtime_contracts COMMAND mosaic_userland_runtime_test)

add_executable(mosaic_userland_environment_test userland_environment_test.cpp)
target_link_libraries(mosaic_userland_environment_test PRIVATE mosaic::runtime)
add_test(NAME userland_environment_contracts COMMAND mosaic_userland_environment_test)

add_executable(mosaic_runtime_process_test runtime_process_test.cpp)
target_link_libraries(mosaic_runtime_process_test PRIVATE mosaic::runtime)
add_test(NAME runtime_process_contracts COMMAND mosaic_runtime_process_test)

add_executable(mosaic_runtime_package_test runtime_package_test.cpp)
target_link_libraries(mosaic_runtime_package_test PRIVATE mosaic::runtime)
add_test(NAME runtime_package_contracts COMMAND mosaic_runtime_package_test)

add_executable(mosaic_runtime_io_ring_test runtime_io_ring_test.cpp)
target_link_libraries(mosaic_runtime_io_ring_test PRIVATE mosaic::core)
add_test(NAME runtime_io_ring_contracts COMMAND mosaic_runtime_io_ring_test)

add_executable(mosaic_sandbox_policy_test sandbox_policy_test.cpp)
target_link_libraries(mosaic_sandbox_policy_test PRIVATE mosaic::process)
add_test(NAME sandbox_policy_contracts COMMAND mosaic_sandbox_policy_test)

add_executable(mosaic_sandbox_capability_security_test sandbox_capability_security_test.cpp)
target_link_libraries(mosaic_sandbox_capability_security_test PRIVATE mosaic::process)
add_test(NAME sandbox_capability_security_contracts COMMAND mosaic_sandbox_capability_security_test)

add_executable(mosaic_network_policy_test network_policy_test.cpp)
target_link_libraries(mosaic_network_policy_test PRIVATE mosaic::process)
add_test(NAME network_policy_contracts COMMAND mosaic_network_policy_test)

add_executable(mosaic_input_geometry_test input_geometry_test.cpp)
target_link_libraries(mosaic_input_geometry_test PRIVATE mosaic::runtime)
add_test(NAME input_geometry_contracts COMMAND mosaic_input_geometry_test)

add_executable(mosaic_touch_input_engine_test touch_input_engine_test.cpp)
target_link_libraries(mosaic_touch_input_engine_test PRIVATE mosaic::runtime)
add_test(NAME touch_input_engine_contracts COMMAND mosaic_touch_input_engine_test)

add_executable(mosaic_touch_input_edge_cases_test touch_input_edge_cases_test.cpp)
target_link_libraries(mosaic_touch_input_edge_cases_test PRIVATE mosaic::runtime)
add_test(NAME touch_input_edge_case_contracts COMMAND mosaic_touch_input_edge_cases_test)

add_executable(mosaic_trackpad_input_engine_test trackpad_input_engine_test.cpp)
target_link_libraries(mosaic_trackpad_input_engine_test PRIVATE mosaic::runtime)
add_test(NAME trackpad_input_engine_contracts COMMAND mosaic_trackpad_input_engine_test)

add_executable(mosaic_input_ring_test input_ring_test.cpp)
target_link_libraries(mosaic_input_ring_test PRIVATE mosaic::core)
add_test(NAME input_ring_contracts COMMAND mosaic_input_ring_test)

add_executable(mosaic_window_surface_protocol_test window_surface_protocol_test.cpp)
target_link_libraries(mosaic_window_surface_protocol_test PRIVATE mosaic::core)
add_test(NAME window_surface_protocol_contracts COMMAND mosaic_window_surface_protocol_test)

add_executable(mosaic_runner_slot_pool_test runner_slot_pool_test.cpp)
target_link_libraries(mosaic_runner_slot_pool_test PRIVATE mosaic::process)
add_test(NAME runner_slot_pool_contracts COMMAND mosaic_runner_slot_pool_test)

add_executable(mosaic_runner_environment_test runner_environment_test.cpp)
target_link_libraries(mosaic_runner_environment_test PRIVATE mosaic::process)
add_test(NAME runner_environment_contracts COMMAND mosaic_runner_environment_test)

add_executable(mosaic_application_container_test application_container_test.cpp)
target_link_libraries(mosaic_application_container_test PRIVATE mosaic::process)
add_test(NAME application_container_contracts COMMAND mosaic_application_container_test)

add_executable(mosaic_application_bundle_layout_test application_bundle_layout_test.cpp)
target_link_libraries(mosaic_application_bundle_layout_test PRIVATE mosaic::process)
add_test(NAME application_bundle_layout_contracts COMMAND mosaic_application_bundle_layout_test)

add_executable(mosaic_guest_artifact_test guest_artifact_test.cpp)
target_link_libraries(mosaic_guest_artifact_test PRIVATE mosaic::process)
add_test(NAME guest_artifact_contracts COMMAND mosaic_guest_artifact_test)
set_tests_properties(guest_artifact_contracts PROPERTIES LABELS "process;runtime;unit")

add_executable(mosaic_vfs_namespace_view_test vfs_namespace_view_test.cpp)
target_link_libraries(mosaic_vfs_namespace_view_test PRIVATE mosaic::vfs)
add_test(NAME vfs_namespace_view_contracts COMMAND mosaic_vfs_namespace_view_test)
set_tests_properties(vfs_namespace_view_contracts PROPERTIES LABELS "vfs;unit;host")

add_executable(mosaic_architecture_test architecture_test.cpp)
target_link_libraries(mosaic_architecture_test PRIVATE
    mosaic::compatibility mosaic::exec mosaic::runtime)
add_test(NAME architecture_contracts COMMAND mosaic_architecture_test)

add_executable(mosaic_support_pack_test support_pack_test.cpp)
target_link_libraries(mosaic_support_pack_test PRIVATE mosaic::compatibility)
add_test(NAME support_pack_contracts COMMAND mosaic_support_pack_test)

add_executable(mosaic_support_project_test support_project_test.cpp)
target_link_libraries(mosaic_support_project_test PRIVATE mosaic::compatibility)
add_test(NAME support_project_contracts COMMAND mosaic_support_project_test)

add_executable(mosaic_compatibility_learning_test compatibility_learning_test.cpp)
target_link_libraries(mosaic_compatibility_learning_test PRIVATE mosaic::compatibility)
add_test(NAME compatibility_learning_contracts COMMAND mosaic_compatibility_learning_test)

add_executable(mosaic_initialization_model_test initialization_model_test.cpp)
target_link_libraries(mosaic_initialization_model_test PRIVATE mosaic::compatibility)
add_test(NAME initialization_model_contracts COMMAND mosaic_initialization_model_test)

add_executable(mosaic_qt_platform_backend_test qt_platform_backend_test.cpp)
target_link_libraries(mosaic_qt_platform_backend_test PRIVATE mosaic::compatibility)
add_test(NAME qt_platform_backend_contracts COMMAND mosaic_qt_platform_backend_test)

add_executable(mosaic_semantic_compatibility_test semantic_compatibility_test.cpp)
target_link_libraries(mosaic_semantic_compatibility_test PRIVATE mosaic::compatibility)
add_test(NAME semantic_compatibility_contracts COMMAND mosaic_semantic_compatibility_test)

add_executable(mosaic_semantic_differential_test semantic_differential_test.cpp)
target_link_libraries(mosaic_semantic_differential_test PRIVATE mosaic::compatibility)
add_test(NAME semantic_differential_contracts COMMAND mosaic_semantic_differential_test)

add_executable(mosaic_diagnostics_window_test diagnostics_window_test.cpp)
target_link_libraries(mosaic_diagnostics_window_test PRIVATE
    mosaic::diagnostics mosaic::input mosaic::windowserver)
add_test(NAME diagnostics_window_contracts COMMAND mosaic_diagnostics_window_test)

add_executable(mosaic_workspace_manager_test workspace_manager_test.cpp)
target_link_libraries(mosaic_workspace_manager_test PRIVATE mosaic::windowserver)
add_test(NAME workspace_manager_contracts COMMAND mosaic_workspace_manager_test)

add_executable(mosaic_application_session_manager_test application_session_manager_test.cpp)
target_link_libraries(mosaic_application_session_manager_test PRIVATE
    mosaic::runtime mosaic::windowserver)
add_test(NAME application_session_manager_contracts COMMAND mosaic_application_session_manager_test)

add_executable(mosaic_swiftui_scene_coordinator_test swiftui_scene_coordinator_test.cpp)
target_link_libraries(mosaic_swiftui_scene_coordinator_test PRIVATE
    mosaic::runtime mosaic::windowserver)
add_test(NAME swiftui_scene_coordinator_contracts COMMAND mosaic_swiftui_scene_coordinator_test)

add_executable(mosaic_swiftui_bootstrap_test swiftui_bootstrap_test.cpp)
target_link_libraries(mosaic_swiftui_bootstrap_test PRIVATE
    mosaic::compatibility mosaic::runtime)
add_test(NAME swiftui_bootstrap_contracts COMMAND mosaic_swiftui_bootstrap_test)

add_executable(mosaic_swiftui_app_lifecycle_test swiftui_app_lifecycle_coordinator_test.cpp)
target_link_libraries(mosaic_swiftui_app_lifecycle_test PRIVATE
    mosaic::runtime mosaic::windowserver)
add_test(NAME swiftui_app_lifecycle_contracts COMMAND mosaic_swiftui_app_lifecycle_test)

add_executable(mosaic_launch_timeline_test launch_timeline_test.cpp)
target_link_libraries(mosaic_launch_timeline_test PRIVATE mosaic::diagnostics)
add_test(NAME launch_timeline_contracts COMMAND mosaic_launch_timeline_test)

if(MOSAIC_ENABLE_EXPERIMENTAL_JIT)
    add_executable(mosaic_jit_test jit_test.cpp)
    target_link_libraries(mosaic_jit_test PRIVATE mosaic::mosaicjit)
    add_test(NAME jit_state_machine COMMAND mosaic_jit_test)
endif()

add_executable(mosaic_loader_test loader_test.cpp)
target_link_libraries(mosaic_loader_test PRIVATE mosaic::loader)
if(TARGET mosaic_guest_math AND TARGET mosaic_guest_facade AND
   TARGET mosaic_hello_app)
    add_test(NAME unit_loader COMMAND mosaic_loader_test
        "$<TARGET_FILE:mosaic_guest_math>"
        "$<TARGET_FILE:mosaic_guest_facade>"
        "$<TARGET_FILE:mosaic_hello_app>")
else()
    add_test(NAME unit_loader COMMAND mosaic_loader_test)
endif()

add_executable(mosaic_mapped_image_translation_test mapped_image_translation_test.cpp)
target_link_libraries(mosaic_mapped_image_translation_test PRIVATE mosaic::loader)
add_test(NAME mapped_image_translation_contracts COMMAND mosaic_mapped_image_translation_test)

if(TARGET mosaic_hello_app AND TARGET mosaic_window_app AND
   TARGET mosaic_legacy_fixups_app)
    add_executable(mosaic_fixups_test fixups_test.cpp)
    target_link_libraries(mosaic_fixups_test PRIVATE mosaic::loader)
    add_test(NAME unit_fixups COMMAND mosaic_fixups_test
        "$<TARGET_FILE:mosaic_hello_app>"
        "$<TARGET_FILE:mosaic_window_app>"
        "$<TARGET_FILE:mosaic_legacy_fixups_app>"
        "$<TARGET_FILE:mosaic_legacy_guest>")
endif()

if(TARGET mosaic_hello_app)
    add_executable(mosaic_compatibility_engine_test compatibility_engine_test.cpp)
    target_link_libraries(mosaic_compatibility_engine_test PRIVATE mosaic::compatibility)
    add_test(NAME compatibility_engine_contracts COMMAND mosaic_compatibility_engine_test
        "$<TARGET_BUNDLE_DIR:mosaic_hello_app>")

    add_executable(mosaic_aot_test aot_test.cpp)
    target_link_libraries(mosaic_aot_test PRIVATE mosaic::aot mosaic::runtime)
    add_test(NAME aot_hello_execute COMMAND mosaic_aot_test
        "$<TARGET_BUNDLE_DIR:mosaic_hello_app>"
        "$<TARGET_FILE:mosaic_hello_app>")
endif()

add_executable(mosaic_apple_disk_unpacker_test apple_disk_unpacker_test.cpp)
target_link_libraries(mosaic_apple_disk_unpacker_test PRIVATE mosaic::vfs)
add_test(NAME apple_disk_unpacker_safety COMMAND mosaic_apple_disk_unpacker_test)

add_executable(mosaic_store_test store_test.cpp)
target_link_libraries(mosaic_store_test PRIVATE mosaic::store)
add_test(NAME store_capability_contracts COMMAND mosaic_store_test)

add_executable(mosaic_application_runtime_plan_test application_runtime_plan_test.cpp)
target_link_libraries(mosaic_application_runtime_plan_test PRIVATE mosaic::runtime)
add_test(NAME application_runtime_plan_contracts COMMAND mosaic_application_runtime_plan_test)

add_executable(mosaic_guest_closure_planner_test guest_closure_planner_test.cpp)
target_link_libraries(mosaic_guest_closure_planner_test PRIVATE mosaic::runtime)
target_include_directories(mosaic_guest_closure_planner_test PRIVATE
    "${CMAKE_SOURCE_DIR}/src/runtime/src")
mosaic_enable_warnings(mosaic_guest_closure_planner_test)
add_dependencies(mosaic_guest_closure_planner_test mosaic_loader_test)
add_test(NAME guest_closure_planner_contracts COMMAND mosaic_guest_closure_planner_test
    $<TARGET_FILE:mosaic_loader_test>)
set_tests_properties(guest_closure_planner_contracts PROPERTIES LABELS "runtime;loader;unit;host")

if(APPLE)
    add_executable(mosaic_darwin_main_abi_test darwin_main_abi_test.cpp)
    target_link_libraries(mosaic_darwin_main_abi_test PRIVATE mosaic::runtime)
    add_test(NAME darwin_main_abi_contracts COMMAND mosaic_darwin_main_abi_test)

    add_executable(mosaic_process_broker_fixture process_semantics_fixture.c)
    target_compile_definitions(mosaic_process_broker_fixture PRIVATE MOSAIC_PROCESS_FIXTURE_BROKER=1)

    add_executable(mosaic_process_fork_exec_fixture process_semantics_fixture.c)
    target_compile_definitions(mosaic_process_fork_exec_fixture PRIVATE MOSAIC_PROCESS_FIXTURE_FORK_EXEC=1)

    add_executable(mosaic_process_clone_fixture process_semantics_fixture.c)
    target_compile_definitions(mosaic_process_clone_fixture PRIVATE MOSAIC_PROCESS_FIXTURE_CLONE=1)

    add_executable(mosaic_process_semantics_test process_semantics_test.cpp)
    target_link_libraries(mosaic_process_semantics_test PRIVATE mosaic::compatibility)
    add_test(NAME process_semantics_contracts COMMAND mosaic_process_semantics_test
        "$<TARGET_FILE:mosaic_process_broker_fixture>"
        "$<TARGET_FILE:mosaic_process_fork_exec_fixture>"
        "$<TARGET_FILE:mosaic_process_clone_fixture>")
endif()

if(MOSAIC_ENABLE_ARM64_DBT AND NOT APPLE)
    add_executable(mosaic_arm64_dbt_runtime_test arm64_dbt_runtime_test.cpp)
    target_link_libraries(mosaic_arm64_dbt_runtime_test PRIVATE mosaic::runtime)
    mosaic_enable_warnings(mosaic_arm64_dbt_runtime_test)
    add_test(NAME arm64_dbt_runtime_end_to_end COMMAND mosaic_arm64_dbt_runtime_test)
    add_test(NAME arm64_dbt_runtime_import_bridge COMMAND mosaic_arm64_dbt_runtime_test --imported)
    add_test(NAME arm64_dbt_runtime_data_bridge COMMAND mosaic_arm64_dbt_runtime_test --data)
    add_test(NAME arm64_dbt_runtime_rejects_raw_host COMMAND mosaic_arm64_dbt_runtime_test --raw-host)
    add_test(NAME arm64_dbt_runtime_dynamic_loading COMMAND mosaic_arm64_dbt_runtime_test --dynamic)
    add_test(NAME arm64_dbt_runtime_objc_message COMMAND mosaic_arm64_dbt_runtime_test --objc-message)
    add_test(NAME arm64_dbt_runtime_objc_super COMMAND mosaic_arm64_dbt_runtime_test --objc-super)
    set_tests_properties(arm64_dbt_runtime_end_to_end arm64_dbt_runtime_import_bridge
        arm64_dbt_runtime_data_bridge arm64_dbt_runtime_rejects_raw_host
        arm64_dbt_runtime_dynamic_loading arm64_dbt_runtime_objc_message
        arm64_dbt_runtime_objc_super
        PROPERTIES LABELS "unit;host;exec;desktop" TIMEOUT 10)
endif()

add_executable(mosaic_apple_archive_probe apple_archive_probe.cpp)
target_link_libraries(mosaic_apple_archive_probe PRIVATE mosaic::packaging)
mosaic_enable_warnings(mosaic_apple_archive_probe)

add_executable(mosaic_windows_path_codec_test windows/windows_path_codec_test.cpp)
target_link_libraries(mosaic_windows_path_codec_test PRIVATE mosaic::vfs)
mosaic_enable_warnings(mosaic_windows_path_codec_test)
add_test(NAME windows_path_codec_contracts COMMAND mosaic_windows_path_codec_test)

if(WIN32)
    add_executable(mosaic_win32_appkit_runtime_test windows/win32_appkit_runtime_test.cpp)
    target_link_libraries(mosaic_win32_appkit_runtime_test PRIVATE mosaic::appkit mosaic::exec mosaic::objc)
    mosaic_enable_warnings(mosaic_win32_appkit_runtime_test)
    add_test(NAME win32_appkit_runtime_contracts COMMAND mosaic_win32_appkit_runtime_test)

    add_executable(mosaic_win32_foundation_provider_test windows/win32_foundation_provider_test.cpp)
    target_link_libraries(mosaic_win32_foundation_provider_test PRIVATE mosaic::runtime mosaic::objc)
    target_include_directories(mosaic_win32_foundation_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_foundation_provider_test)
    add_test(NAME win32_foundation_provider_contracts COMMAND mosaic_win32_foundation_provider_test)
    set_tests_properties(win32_foundation_provider_contracts PROPERTIES
        LABELS "runtime;foundation;compatibility;provider;unit;host")

    add_executable(mosaic_win32_foundation_runtime_test
        windows/win32_foundation_runtime_test.cpp)
    target_link_libraries(mosaic_win32_foundation_runtime_test PRIVATE
        mosaic::runtime mosaic::objc)
    target_include_directories(mosaic_win32_foundation_runtime_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_foundation_runtime_test)
    add_test(NAME win32_foundation_runtime_contracts
        COMMAND mosaic_win32_foundation_runtime_test)
    set_tests_properties(win32_foundation_runtime_contracts PROPERTIES
        LABELS "runtime;foundation;compatibility;unit;host")

    add_executable(mosaic_win32_corefoundation_runtime_test
        windows/win32_corefoundation_runtime_test.cpp)
    target_link_libraries(mosaic_win32_corefoundation_runtime_test PRIVATE
        mosaic::runtime mosaic::objc)
    target_include_directories(mosaic_win32_corefoundation_runtime_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_corefoundation_runtime_test)
    add_test(NAME win32_corefoundation_runtime_contracts
        COMMAND mosaic_win32_corefoundation_runtime_test)
    set_tests_properties(win32_corefoundation_runtime_contracts PROPERTIES
        LABELS "runtime;corefoundation;compatibility;unit;host")

    add_executable(mosaic_win32_coregraphics_provider_test windows/win32_coregraphics_provider_test.cpp)
    target_link_libraries(mosaic_win32_coregraphics_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_coregraphics_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_coregraphics_provider_test)
    add_test(NAME win32_coregraphics_provider_contracts COMMAND mosaic_win32_coregraphics_provider_test)
    set_tests_properties(win32_coregraphics_provider_contracts PROPERTIES
        LABELS "runtime;coregraphics;compatibility;provider;unit;host")

    add_executable(mosaic_win32_coretext_provider_test
        windows/win32_coretext_provider_test.cpp)
    target_link_libraries(mosaic_win32_coretext_provider_test PRIVATE
        mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_coretext_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_coretext_provider_test)
    add_test(NAME win32_coretext_provider_contracts
        COMMAND mosaic_win32_coretext_provider_test)
    set_tests_properties(win32_coretext_provider_contracts PROPERTIES
        LABELS "runtime;coretext;compatibility;provider;unit;host")

    add_executable(mosaic_win32_launchservices_provider_test
        windows/win32_launchservices_provider_test.cpp)
    target_link_libraries(mosaic_win32_launchservices_provider_test PRIVATE
        mosaic::runtime mosaic::exec mosaic::objc)
    target_include_directories(mosaic_win32_launchservices_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_launchservices_provider_test)
    add_test(NAME win32_launchservices_provider_contracts
        COMMAND mosaic_win32_launchservices_provider_test)
    set_tests_properties(win32_launchservices_provider_contracts PROPERTIES
        LABELS "runtime;coreservices;launchservices;uti;compatibility;provider;unit;host")

    add_executable(mosaic_win32_opengl_provider_test windows/win32_opengl_provider_test.cpp)
    target_link_libraries(mosaic_win32_opengl_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_opengl_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_opengl_provider_test)
    add_test(NAME win32_opengl_provider_contracts COMMAND mosaic_win32_opengl_provider_test)
    set_tests_properties(win32_opengl_provider_contracts PROPERTIES
        LABELS "runtime;opengl;m8;compatibility;provider;unit;host")

    add_executable(mosaic_win32_cgl_provider_test windows/win32_cgl_provider_test.cpp)
    target_link_libraries(mosaic_win32_cgl_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_cgl_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_cgl_provider_test)
    add_test(NAME win32_cgl_provider_contracts COMMAND mosaic_win32_cgl_provider_test)
    set_tests_properties(win32_cgl_provider_contracts PROPERTIES
        LABELS "runtime;opengl;cgl;m8;compatibility;provider;unit;host")

    add_executable(mosaic_win32_coreservices_provider_test windows/win32_coreservices_provider_test.cpp)
    target_link_libraries(mosaic_win32_coreservices_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_coreservices_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_coreservices_provider_test)
    add_test(NAME win32_coreservices_provider_contracts COMMAND mosaic_win32_coreservices_provider_test)
    set_tests_properties(win32_coreservices_provider_contracts PROPERTIES
        LABELS "runtime;coreservices;compatibility;provider;unit;host")

    add_executable(mosaic_win32_cfnetwork_provider_test windows/win32_cfnetwork_provider_test.cpp)
    target_link_libraries(mosaic_win32_cfnetwork_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_cfnetwork_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_cfnetwork_provider_test)
    add_test(NAME win32_cfnetwork_provider_contracts COMMAND mosaic_win32_cfnetwork_provider_test)
    set_tests_properties(win32_cfnetwork_provider_contracts PROPERTIES
        LABELS "runtime;cfnetwork;compatibility;provider;unit;host")

    add_executable(mosaic_win32_imageio_provider_test windows/win32_imageio_provider_test.cpp)
    target_link_libraries(mosaic_win32_imageio_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_imageio_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_imageio_provider_test)
    add_test(NAME win32_imageio_provider_contracts COMMAND mosaic_win32_imageio_provider_test)
    set_tests_properties(win32_imageio_provider_contracts PROPERTIES
        LABELS "runtime;imageio;compatibility;provider;concurrency;unit;host")

    add_executable(mosaic_win32_security_provider_test windows/win32_security_provider_test.cpp)
    target_link_libraries(mosaic_win32_security_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_security_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_security_provider_test)
    add_test(NAME win32_security_provider_contracts COMMAND mosaic_win32_security_provider_test)
    set_tests_properties(win32_security_provider_contracts PROPERTIES
        LABELS "runtime;security;compatibility;provider;unit;host")

    add_executable(mosaic_win32_text_input_sources_provider_test
        windows/win32_text_input_sources_provider_test.cpp)
    target_link_libraries(mosaic_win32_text_input_sources_provider_test PRIVATE
        mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_text_input_sources_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_text_input_sources_provider_test)
    add_test(NAME win32_text_input_sources_provider_contracts
        COMMAND mosaic_win32_text_input_sources_provider_test)
    set_tests_properties(win32_text_input_sources_provider_contracts PROPERTIES
        LABELS "runtime;carbon;input;compatibility;provider;unit;host")

    add_executable(mosaic_win32_uti_provider_test windows/win32_uti_provider_test.cpp)
    target_link_libraries(mosaic_win32_uti_provider_test PRIVATE mosaic::runtime mosaic::exec mosaic::objc)
    target_include_directories(mosaic_win32_uti_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_uti_provider_test)
    add_test(NAME win32_uti_provider_contracts COMMAND mosaic_win32_uti_provider_test)
    set_tests_properties(win32_uti_provider_contracts PROPERTIES
        LABELS "runtime;uti;compatibility;provider;unit;host")

    add_executable(mosaic_win32_packagekit_provider_test
        windows/win32_packagekit_provider_test.cpp)
    target_link_libraries(mosaic_win32_packagekit_provider_test PRIVATE
        mosaic::runtime mosaic::exec mosaic::objc)
    target_include_directories(mosaic_win32_packagekit_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_packagekit_provider_test)
    add_test(NAME win32_packagekit_provider_contracts
        COMMAND mosaic_win32_packagekit_provider_test)
    set_tests_properties(win32_packagekit_provider_contracts PROPERTIES
        LABELS "runtime;packagekit;compatibility;provider;unit;host")

    add_executable(mosaic_win32_iokit_provider_test windows/win32_iokit_provider_test.cpp)
    target_link_libraries(mosaic_win32_iokit_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_iokit_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_iokit_provider_test)
    add_test(NAME win32_iokit_provider_contracts COMMAND mosaic_win32_iokit_provider_test)
    set_tests_properties(win32_iokit_provider_contracts PROPERTIES
        LABELS "runtime;iokit;compatibility;provider;unit;host")

    add_executable(mosaic_win32_libobjc_provider_test windows/win32_libobjc_provider_test.cpp)
    target_link_libraries(mosaic_win32_libobjc_provider_test PRIVATE
        mosaic::runtime mosaic::appkit mosaic::exec mosaic::objc)
    target_include_directories(mosaic_win32_libobjc_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_libobjc_provider_test)
    add_test(NAME win32_libobjc_provider_contracts COMMAND mosaic_win32_libobjc_provider_test)

    add_executable(mosaic_win32_guest_dynamic_linker_test
        windows/win32_guest_dynamic_linker_test.cpp)
    target_link_libraries(mosaic_win32_guest_dynamic_linker_test PRIVATE mosaic::runtime)
    target_include_directories(mosaic_win32_guest_dynamic_linker_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_guest_dynamic_linker_test)
    add_test(NAME win32_guest_dynamic_linker_contracts
        COMMAND mosaic_win32_guest_dynamic_linker_test)
    set_tests_properties(win32_guest_dynamic_linker_contracts PROPERTIES
        LABELS "runtime;loader;concurrency;security;unit;host")

    add_executable(mosaic_win32_libsystem_provider_test windows/win32_libsystem_provider_test.cpp)
    target_link_libraries(mosaic_win32_libsystem_provider_test PRIVATE mosaic::runtime mosaic::exec)
    target_include_directories(mosaic_win32_libsystem_provider_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_libsystem_provider_test)
    add_test(NAME win32_libsystem_provider_contracts COMMAND mosaic_win32_libsystem_provider_test)
    set_tests_properties(win32_libsystem_provider_contracts PROPERTIES
        LABELS "runtime;compatibility;provider;unit;host")

    add_executable(mosaic_win32_guest_synchronization_test
        windows/win32_guest_synchronization_test.cpp)
    target_link_libraries(mosaic_win32_guest_synchronization_test PRIVATE
        mosaic::runtime mosaic::core)
    target_include_directories(mosaic_win32_guest_synchronization_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/runtime/src")
    mosaic_enable_warnings(mosaic_win32_guest_synchronization_test)
    add_test(NAME win32_guest_synchronization_contracts
        COMMAND mosaic_win32_guest_synchronization_test)
    set_tests_properties(win32_guest_synchronization_contracts PROPERTIES
        LABELS "runtime;compatibility;threads;unit;host")
endif()

add_executable(mosaic_win32_guest_return_arena_test
    windows/win32_guest_return_arena_test.cpp
    "${PROJECT_SOURCE_DIR}/src/runtime/src/windows/Win32GuestReturnArena.cpp")
target_link_libraries(mosaic_win32_guest_return_arena_test PRIVATE mosaic::core)
target_include_directories(mosaic_win32_guest_return_arena_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src/runtime/src"
    "${PROJECT_SOURCE_DIR}/src/process/include")
mosaic_enable_warnings(mosaic_win32_guest_return_arena_test)
add_test(NAME win32_guest_return_arena_contracts
    COMMAND mosaic_win32_guest_return_arena_test)
set_tests_properties(win32_guest_return_arena_contracts PROPERTIES
    LABELS "runtime;windows;memory;concurrency;unit;host")

if(MOSAIC_BUILD_LEGACY32)
    include("${CMAKE_CURRENT_LIST_DIR}/Legacy32Tests.cmake")
endif()

mosaic_label_current_directory_tests(BASE_LABELS unit host)

if(UNIX)
    add_executable(mosaic_provider_stdio_test provider_stdio_test.cpp)
    target_link_libraries(mosaic_provider_stdio_test PRIVATE mosaic::runtime)
    add_test(NAME unit_provider_stdio COMMAND mosaic_provider_stdio_test)
    set_tests_properties(unit_provider_stdio PROPERTIES TIMEOUT 30)
endif()

add_executable(mosaic_application_installer_test application_installer_test.cpp)
target_link_libraries(mosaic_application_installer_test PRIVATE mosaic::installer)
add_test(NAME application_installer_contracts COMMAND mosaic_application_installer_test)
set_tests_properties(application_installer_contracts PROPERTIES LABELS "installer;packaging;host;unit")
mosaic_copy_runtime_dlls(mosaic_application_installer_test)
mosaic_enable_long_paths(mosaic_application_installer_test)
