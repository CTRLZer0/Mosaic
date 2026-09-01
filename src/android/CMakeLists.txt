find_package(ZLIB REQUIRED)

# Android is a semantic adapter over Mosaic's existing runtime substrate. Keep
# these dependencies explicit so new Android code does not grow parallel VFS,
# sandbox, graphics, input or window-server implementations.
mosaic_add_module(mosaic_android DEPS
    core
    process
    vfs
    graphics
    windowserver)
target_link_libraries(mosaic_android PRIVATE ZLIB::ZLIB)

if(MOSAIC_BUILD_TESTS)
    add_executable(mosaic_android_graphics_surface_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_graphics_surface_test.cpp")
    target_include_directories(mosaic_android_graphics_surface_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_graphics_surface_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_graphics_surface_test)
    add_test(NAME android_graphics_surface_contracts
        COMMAND mosaic_android_graphics_surface_test)

    add_executable(mosaic_android_runtime_graphics_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_runtime_graphics_test.cpp")
    target_include_directories(mosaic_android_runtime_graphics_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_runtime_graphics_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_runtime_graphics_test)
    add_test(NAME android_runtime_graphics_contracts
        COMMAND mosaic_android_runtime_graphics_test)

    add_executable(mosaic_android_native_graphics_abi_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_native_graphics_abi_test.cpp")
    target_include_directories(mosaic_android_native_graphics_abi_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_native_graphics_abi_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_native_graphics_abi_test)
    add_test(NAME android_native_graphics_abi_contracts
        COMMAND mosaic_android_native_graphics_abi_test)

    add_executable(mosaic_android_native_window_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_native_window_test.cpp")
    target_include_directories(mosaic_android_native_window_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_native_window_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_native_window_test)
    add_test(NAME android_native_window_contracts
        COMMAND mosaic_android_native_window_test)

    add_executable(mosaic_android_asset_manager_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_asset_manager_test.cpp")
    target_include_directories(mosaic_android_asset_manager_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_asset_manager_test PRIVATE
        mosaic::android ZLIB::ZLIB)
    mosaic_enable_warnings(mosaic_android_asset_manager_test)
    add_test(NAME android_asset_manager_contracts
        COMMAND mosaic_android_asset_manager_test)

    add_executable(mosaic_android_libandroid_abi_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_libandroid_abi_test.cpp")
    target_include_directories(mosaic_android_libandroid_abi_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_libandroid_abi_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_libandroid_abi_test)
    add_test(NAME android_libandroid_abi_contracts
        COMMAND mosaic_android_libandroid_abi_test)

    add_executable(mosaic_android_surfaceview_session_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_surfaceview_session_test.cpp")
    target_include_directories(mosaic_android_surfaceview_session_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_surfaceview_session_test PRIVATE
        mosaic::android ZLIB::ZLIB)
    mosaic_enable_warnings(mosaic_android_surfaceview_session_test)
    add_test(NAME android_surfaceview_session_contracts
        COMMAND mosaic_android_surfaceview_session_test)

    add_executable(mosaic_android_native_linker_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_native_linker_test.cpp")
    target_include_directories(mosaic_android_native_linker_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_native_linker_test PRIVATE
        mosaic::android ZLIB::ZLIB)
    mosaic_enable_warnings(mosaic_android_native_linker_test)
    add_test(NAME android_native_linker_contracts
        COMMAND mosaic_android_native_linker_test)

    add_executable(mosaic_android_native_image_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_native_image_test.cpp")
    target_include_directories(mosaic_android_native_image_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_native_image_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_native_image_test)
    add_test(NAME android_native_image_contracts
        COMMAND mosaic_android_native_image_test)

    add_executable(mosaic_android_elf_dynamic_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_elf_dynamic_test.cpp")
    target_include_directories(mosaic_android_elf_dynamic_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_elf_dynamic_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_elf_dynamic_test)
    add_test(NAME android_elf_dynamic_contracts
        COMMAND mosaic_android_elf_dynamic_test)

    add_executable(mosaic_android_relocations_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_relocations_test.cpp")
    target_include_directories(mosaic_android_relocations_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_relocations_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_relocations_test)
    add_test(NAME android_relocations_contracts
        COMMAND mosaic_android_relocations_test)

    add_executable(mosaic_android_native_symbols_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_native_symbols_test.cpp")
    target_include_directories(mosaic_android_native_symbols_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_native_symbols_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_native_symbols_test)
    add_test(NAME android_native_symbols_contracts
        COMMAND mosaic_android_native_symbols_test)

    add_executable(mosaic_android_native_relocator_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_native_relocator_test.cpp")
    target_include_directories(mosaic_android_native_relocator_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_native_relocator_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_native_relocator_test)
    add_test(NAME android_native_relocator_contracts
        COMMAND mosaic_android_native_relocator_test)

    add_executable(mosaic_android_jni_bootstrap_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_jni_bootstrap_test.cpp")
    target_include_directories(mosaic_android_jni_bootstrap_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_jni_bootstrap_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_jni_bootstrap_test)
    add_test(NAME android_jni_bootstrap_contracts
        COMMAND mosaic_android_jni_bootstrap_test)

    add_executable(mosaic_android_native_loader_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_native_loader_test.cpp")
    target_include_directories(mosaic_android_native_loader_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_native_loader_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_native_loader_test)
    add_test(NAME android_native_loader_contracts
        COMMAND mosaic_android_native_loader_test)

    add_executable(mosaic_android_native_initializers_test
        "${PROJECT_SOURCE_DIR}/tests/unit/android_native_initializers_test.cpp")
    target_include_directories(mosaic_android_native_initializers_test PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/unit")
    target_link_libraries(mosaic_android_native_initializers_test PRIVATE mosaic::android)
    mosaic_enable_warnings(mosaic_android_native_initializers_test)
    add_test(NAME android_native_initializers_contracts
        COMMAND mosaic_android_native_initializers_test)
endif()
