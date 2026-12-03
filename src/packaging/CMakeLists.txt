if(NOT TARGET liblzma)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    # xz is an implementation dependency, not part of Mosaic's test surface.
    # Prevent its own CTest targets from leaking into the parent build while
    # preserving the caller's BUILD_TESTING value for Mosaic itself.
    set(_MOSAIC_SAVED_BUILD_TESTING "${BUILD_TESTING}")
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    add_subdirectory(
        "${PROJECT_SOURCE_DIR}/third_party/xz"
        "${CMAKE_CURRENT_BINARY_DIR}/xz"
        EXCLUDE_FROM_ALL)
    set(BUILD_TESTING "${_MOSAIC_SAVED_BUILD_TESTING}" CACHE BOOL "" FORCE)
    unset(_MOSAIC_SAVED_BUILD_TESTING)
endif()

mosaic_add_module(mosaic_packaging DEPS core platform vfs)

target_link_libraries(mosaic_packaging PRIVATE liblzma)
target_include_directories(mosaic_packaging PRIVATE
    "${PROJECT_SOURCE_DIR}/third_party/xz/src/liblzma/api")

if(MOSAIC_BUILD_TESTS)
    add_executable(mosaic_cpio_extractor_security_test
        "${PROJECT_SOURCE_DIR}/tests/unit/cpio_extractor_security_test.cpp")
    target_link_libraries(mosaic_cpio_extractor_security_test PRIVATE mosaic::packaging)
    target_include_directories(mosaic_cpio_extractor_security_test PRIVATE
        "${PROJECT_SOURCE_DIR}/src/packaging/src/archive")
    mosaic_enable_warnings(mosaic_cpio_extractor_security_test)
    add_test(NAME cpio_extractor_security_contracts COMMAND mosaic_cpio_extractor_security_test)

    add_executable(mosaic_xar_security_test
        "${PROJECT_SOURCE_DIR}/tests/unit/xar_security_test.cpp")
    target_link_libraries(mosaic_xar_security_test PRIVATE mosaic::packaging)
    if(NOT MSVC)
        # The contract relies on assert() checks; keep them active in release.
        target_compile_options(mosaic_xar_security_test PRIVATE -UNDEBUG)
    endif()
    mosaic_enable_warnings(mosaic_xar_security_test)
    add_test(NAME xar_security_contracts COMMAND mosaic_xar_security_test)
endif()
