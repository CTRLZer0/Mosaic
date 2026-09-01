set(MOSAIC_EXCEPTIONS_EXECUTABLE MosaicExceptions)
configure_file(Info.plist.in MosaicExceptions-Info.plist @ONLY)

add_library(mosaic_exception_guest SHARED guest.cpp)
set_target_properties(mosaic_exception_guest PROPERTIES
    OUTPUT_NAME MosaicExceptionGuest
    MACOSX_RPATH ON)
mosaic_enable_warnings(mosaic_exception_guest)

add_executable(mosaic_exceptions_app MACOSX_BUNDLE main.cpp)
set_target_properties(mosaic_exceptions_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_EXCEPTIONS_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST
        "${CMAKE_CURRENT_BINARY_DIR}/MosaicExceptions-Info.plist"
    BUILD_RPATH "@executable_path/../Frameworks")
target_link_libraries(mosaic_exceptions_app PRIVATE mosaic_exception_guest)
mosaic_enable_warnings(mosaic_exceptions_app)

add_custom_command(TARGET mosaic_exceptions_app POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_BUNDLE_DIR:mosaic_exceptions_app>/Contents/Frameworks"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:mosaic_exception_guest>"
        "$<TARGET_BUNDLE_DIR:mosaic_exceptions_app>/Contents/Frameworks/$<TARGET_FILE_NAME:mosaic_exception_guest>"
    VERBATIM)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_exceptions_native COMMAND mosaic_exceptions_app)
    set_tests_properties(app_exceptions_native PROPERTIES
        PASS_REGULAR_EXPRESSION "C[+][+] exception crossed guest frames")

    add_test(NAME app_exceptions_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_exceptions_app>")
    set_tests_properties(app_exceptions_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "C[+][+] exception crossed guest frames")

    add_test(NAME app_exceptions_unwind_registration
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_exceptions_app>")
    set_tests_properties(app_exceptions_unwind_registration PROPERTIES
        PASS_REGULAR_EXPRESSION "Unwind images: 2")
endif()
