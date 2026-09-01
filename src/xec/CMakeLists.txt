mosaic_add_module(mosaic_xec DEPS core graphics)

target_link_libraries(mosaic_xec PUBLIC mosaicxec::core)

if(MOSAIC_ENABLE_XEC_METAL)
    target_link_libraries(mosaic_xec PUBLIC mosaicxec::metal)
endif()

target_compile_definitions(mosaic_xec PUBLIC
    MOSAIC_ENABLE_XEC=1
    MOSAIC_ENABLE_XEC_METAL=$<BOOL:${MOSAIC_ENABLE_XEC_METAL}>)
