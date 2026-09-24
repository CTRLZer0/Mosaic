# Contract suite for the external MosaicAndroid module. The runtime implementation
# lives in CTRLZer0/MosaicAndroid; Mosaic owns these tests because they validate
# the host/module boundary and the shared Mosaic contracts it consumes.

function(mosaic_add_android_contract name)
    set(target "mosaic_android_${name}_test")
    add_executable(${target}
        "${CMAKE_CURRENT_LIST_DIR}/android_${name}_test.cpp")
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}")
    target_link_libraries(${target} PRIVATE mosaic::android ZLIB::ZLIB)
    mosaic_enable_warnings(${target})
    add_test(NAME "android_${name}_contracts" COMMAND ${target})
endfunction()

foreach(contract IN ITEMS
    apk_package
    manifest
    binary_xml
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
    resource_table
    libandroid_abi
    bionic_abi
    bionic_network
    bionic_system
    bionic_final
    deferred_graphics
    surfaceview_session
    elf
    elf_dynamic
    relocations
    native_linker
    native_image
    native_symbols
    native_relocator
    native_call_gate
    jni_bootstrap
    native_loader
    native_initializers
    native_method_invoker
    jni_references
    jni_runtime)
    mosaic_add_android_contract(${contract})
endforeach()
