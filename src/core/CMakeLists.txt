mosaic_add_module(mosaic_core)

if(MOSAIC_BUILD_TESTS)
    foreach(contract IN ITEMS guest_window_protocol surface_slot_file log atomic_file)
        set(target "mosaic_${contract}_test")
        add_executable(${target}
            "${PROJECT_SOURCE_DIR}/tests/unit/${contract}_test.cpp")
        target_link_libraries(${target} PRIVATE mosaic::core)
        mosaic_enable_warnings(${target})
        add_test(NAME "${contract}_contracts" COMMAND ${target})
    endforeach()
endif()
