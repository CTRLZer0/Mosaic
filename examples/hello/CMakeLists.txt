set(MOSAIC_HELLO_EXECUTABLE MosaicHello)
configure_file(Info.plist.in MosaicHello-Info.plist @ONLY)

add_library(mosaic_hello_optional SHARED optional.cpp)
set_target_properties(mosaic_hello_optional PROPERTIES
    OUTPUT_NAME MosaicHelloOptional
    MACOSX_RPATH ON)
mosaic_enable_warnings(mosaic_hello_optional)

add_executable(mosaic_hello_app MACOSX_BUNDLE main.cpp)
set_target_properties(mosaic_hello_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_HELLO_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicHello-Info.plist")
add_dependencies(mosaic_hello_app mosaic_hello_optional)
target_link_options(mosaic_hello_app PRIVATE
    "LINKER:-weak_library,$<TARGET_FILE:mosaic_hello_optional>")
mosaic_enable_warnings(mosaic_hello_app)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_hello_native COMMAND mosaic_hello_app)
    set_tests_properties(app_hello_native PROPERTIES
        PASS_REGULAR_EXPRESSION "Hello from the first Mosaic test app")

    add_test(NAME app_hello_preflight
        COMMAND mosaic_run "$<TARGET_BUNDLE_DIR:mosaic_hello_app>")
    set_tests_properties(app_hello_preflight PROPERTIES
        PASS_REGULAR_EXPRESSION "\\[weak-missing\\].*MosaicHelloOptional;Preflight:   READY")

    add_test(NAME app_hello_prepare
        COMMAND mosaic_run --prepare "$<TARGET_BUNDLE_DIR:mosaic_hello_app>")
    set_tests_properties(app_hello_prepare PROPERTIES
        PASS_REGULAR_EXPRESSION "Preparation: READY")

    add_test(NAME app_hello_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_hello_app>")
    set_tests_properties(app_hello_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "Hello from the first Mosaic test app")
endif()
