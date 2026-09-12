mosaic_add_module(mosaic_legacy32 DEPS core loader vfs)

if(APPLE)
    find_library(MOSAIC_LEGACY32_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    target_link_libraries(mosaic_legacy32 PUBLIC "${MOSAIC_LEGACY32_FOUNDATION_FRAMEWORK}")
endif()
