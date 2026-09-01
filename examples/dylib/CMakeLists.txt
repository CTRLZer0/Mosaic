add_library(mosaic_guest_base SHARED base.cpp)
set_target_properties(mosaic_guest_base PROPERTIES
    OUTPUT_NAME MosaicGuestBase
    MACOSX_RPATH ON)
mosaic_enable_warnings(mosaic_guest_base)

add_library(mosaic_guest_facade SHARED facade.cpp)
set_target_properties(mosaic_guest_facade PROPERTIES
    OUTPUT_NAME MosaicGuestFacade
    MACOSX_RPATH ON)
add_dependencies(mosaic_guest_facade mosaic_guest_base)
target_link_options(mosaic_guest_facade PRIVATE
    "LINKER:-reexport_library,$<TARGET_FILE:mosaic_guest_base>")
mosaic_enable_warnings(mosaic_guest_facade)

add_library(mosaic_guest_math SHARED math.cpp)
set_target_properties(mosaic_guest_math PROPERTIES
    OUTPUT_NAME MosaicGuestMath
    MACOSX_RPATH ON)
target_link_libraries(mosaic_guest_math PRIVATE mosaic_guest_base)
mosaic_enable_warnings(mosaic_guest_math)

add_library(mosaic_guest_object SHARED GuestObject.m)
set_target_properties(mosaic_guest_object PROPERTIES
    OUTPUT_NAME MosaicGuestObject
    MACOSX_RPATH ON)
find_library(MOSAIC_DYLIB_FOUNDATION_FRAMEWORK Foundation REQUIRED)
target_link_libraries(mosaic_guest_object
    PRIVATE "${MOSAIC_DYLIB_FOUNDATION_FRAMEWORK}")
mosaic_enable_warnings(mosaic_guest_object)

set(MOSAIC_DYLIB_EXECUTABLE MosaicDylib)
configure_file(Info.plist.in MosaicDylib-Info.plist @ONLY)

add_executable(mosaic_dylib_app MACOSX_BUNDLE main.mm)
set_target_properties(mosaic_dylib_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_DYLIB_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicDylib-Info.plist"
    BUILD_RPATH "@executable_path/../Frameworks;@executable_path/../Shared")
target_link_libraries(mosaic_dylib_app
    PRIVATE mosaic_guest_math mosaic_guest_facade mosaic_guest_object
            "${MOSAIC_DYLIB_FOUNDATION_FRAMEWORK}")
target_link_directories(mosaic_dylib_app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
mosaic_enable_warnings(mosaic_dylib_app)

add_custom_command(TARGET mosaic_dylib_app POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>/Contents/Frameworks"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>/Contents/Shared"
    COMMAND "${CMAKE_COMMAND}" -E rm -f
        "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>/Contents/Frameworks/$<TARGET_FILE_NAME:mosaic_guest_base>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:mosaic_guest_math>"
        "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>/Contents/Frameworks/$<TARGET_FILE_NAME:mosaic_guest_math>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:mosaic_guest_base>"
        "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>/Contents/Shared/$<TARGET_FILE_NAME:mosaic_guest_base>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:mosaic_guest_object>"
        "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>/Contents/Frameworks/$<TARGET_FILE_NAME:mosaic_guest_object>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:mosaic_guest_facade>"
        "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>/Contents/Frameworks/$<TARGET_FILE_NAME:mosaic_guest_facade>"
    VERBATIM)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_dylib_preflight
        COMMAND mosaic_run "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>")
    set_tests_properties(app_dylib_preflight PROPERTIES
        PASS_REGULAR_EXPRESSION "\\[guest\\].*libMosaicGuestMath.dylib")

    add_test(NAME app_dylib_prepare
        COMMAND mosaic_run --prepare "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>")
    set_tests_properties(app_dylib_prepare PROPERTIES
        PASS_REGULAR_EXPRESSION "Preparation: READY")

    add_test(NAME app_dylib_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>")
    set_tests_properties(app_dylib_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "guest dylib returned 42 and Objective-C 42, re-export 21, isolated TLV")

    add_test(NAME app_dylib_initializer_count
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>")
    set_tests_properties(app_dylib_initializer_count PROPERTIES
        PASS_REGULAR_EXPRESSION "Initializers: 2")

    add_test(NAME app_dylib_tlv_count
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_dylib_app>")
    set_tests_properties(app_dylib_tlv_count PROPERTIES
        PASS_REGULAR_EXPRESSION "TLV images:   1")
endif()
