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
    function(mosaic_add_android_contract name)
        set(target "mosaic_android_${name}_test")
        add_executable(${target}
            "${PROJECT_SOURCE_DIR}/tests/unit/android_${name}_test.cpp")
        target_include_directories(${target} PRIVATE
            "${PROJECT_SOURCE_DIR}/tests/unit")
        target_link_libraries(${target} PRIVATE mosaic::android ZLIB::ZLIB)
        mosaic_enable_warnings(${target})
        add_test(NAME "android_${name}_contracts" COMMAND ${target})
    endfunction()

    foreach(contract IN ITEMS
        apk_package
        manifest
        dex
        dex_metadata
        dex_invoke
        execution
        execution_ui
        platform_backend
        activity_window
        runtime_session
        graphics_surface
        runtime_graphics
        native_graphics_abi
        native_window
        asset_manager
        libandroid_abi
        surfaceview_session
        elf
        elf_dynamic
        relocations
        native_linker
        native_image
        native_symbols
        native_relocator
        jni_bootstrap
        native_loader
        native_initializers
        native_method_invoker
        jni_references
        jni_runtime)
        mosaic_add_android_contract(${contract})
    endforeach()
endif()
