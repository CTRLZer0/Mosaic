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
endif()
