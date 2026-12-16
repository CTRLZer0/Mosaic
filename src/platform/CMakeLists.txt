mosaic_add_module(mosaic_platform DEPS core)

if(APPLE)
    find_library(MOSAIC_PLATFORM_AUDIOTOOLBOX_FRAMEWORK AudioToolbox REQUIRED)
    target_link_libraries(mosaic_platform PUBLIC "${MOSAIC_PLATFORM_AUDIOTOOLBOX_FRAMEWORK}")
elseif(WIN32)
    target_link_libraries(mosaic_platform PUBLIC kernel32 bcrypt ws2_32)
    target_include_directories(mosaic_platform PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/compat>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/compat-win>)
elseif(UNIX AND NOT APPLE)
    target_link_libraries(mosaic_platform PUBLIC ${CMAKE_DL_LIBS})
    target_include_directories(mosaic_platform PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/compat>)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Crypto.cpp already selects OpenSSL EVP on non-Apple POSIX hosts.
        # Naming the dependency here keeps Linux host builds explicit instead
        # of failing at link time; it is inert on Windows and Apple builds.
        find_package(OpenSSL REQUIRED COMPONENTS Crypto)
        target_link_libraries(mosaic_platform PUBLIC OpenSSL::Crypto)
    endif()
endif()

# WS-8 Linux host scaffold. Remains dormant and opt-in: default mobile and
# desktop builds must not acquire Linux targets or dependencies.
option(MOSAIC_BUILD_LINUX_HOST_SCAFFOLD
    "Build the dormant Linux host-boundary scaffold (Linux hosts only)" OFF)
if(MOSAIC_BUILD_LINUX_HOST_SCAFFOLD)
    if(NOT UNIX OR APPLE OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR
            "MOSAIC_BUILD_LINUX_HOST_SCAFFOLD is only supported on Linux hosts; "
            "disable it on this platform.")
    endif()
    add_subdirectory(linux)
endif()
