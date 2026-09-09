mosaic_add_module(mosaic_objc DEPS core loader)

if(APPLE)
    find_library(MOSAIC_OBJC_LIBRARY objc REQUIRED)
    target_link_libraries(mosaic_objc PUBLIC "${MOSAIC_OBJC_LIBRARY}")
endif()

if(MOSAIC_BUILD_TESTS AND NOT APPLE)
    add_executable(mosaic_objc_portable_runtime_test tests/portable_runtime_test.cpp)
    target_link_libraries(mosaic_objc_portable_runtime_test PRIVATE mosaic::objc mosaic::platform)
    mosaic_enable_warnings(mosaic_objc_portable_runtime_test)
    add_test(NAME objc_portable_runtime_contracts COMMAND mosaic_objc_portable_runtime_test)
    set_tests_properties(objc_portable_runtime_contracts PROPERTIES LABELS "unit;objc;desktop")
endif()
