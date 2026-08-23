mosaic_add_module(mosaic_exec DEPS core loader)

if(APPLE)
    find_library(MOSAIC_EXEC_SECURITY_LIBRARY Security REQUIRED)
    target_link_libraries(mosaic_exec PUBLIC "${MOSAIC_EXEC_SECURITY_LIBRARY}")
endif()
