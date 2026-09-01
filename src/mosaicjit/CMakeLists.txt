mosaic_add_module(mosaic_mosaicjit DEPS core exec)

if(APPLE)
    find_library(MOSAIC_SECURITY_LIBRARY Security REQUIRED)
    target_link_libraries(mosaic_mosaicjit PUBLIC "${MOSAIC_SECURITY_LIBRARY}")
endif()
