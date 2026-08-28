mosaic_add_module(mosaic_exec DEPS core loader)

# Device JIT is not part of Mosaic's supported execution path. Keep the
# implementation available only for explicit research builds while preserving
# the provider interfaces/enums for compatibility with older diagnostics and
# profile data.
if(NOT MOSAIC_ENABLE_EXPERIMENTAL_JIT)
    get_target_property(_mosaic_exec_sources mosaic_exec SOURCES)
    list(FILTER _mosaic_exec_sources EXCLUDE REGEX ".*/DebugJITProvider\\.cpp$")
    set_property(TARGET mosaic_exec PROPERTY SOURCES "${_mosaic_exec_sources}")
endif()

target_compile_definitions(mosaic_exec PUBLIC
    MOSAIC_ENABLE_EXPERIMENTAL_JIT=$<BOOL:${MOSAIC_ENABLE_EXPERIMENTAL_JIT}>)

if(APPLE AND MOSAIC_ENABLE_EXPERIMENTAL_JIT)
    find_library(MOSAIC_EXEC_SECURITY_LIBRARY Security REQUIRED)
    target_link_libraries(mosaic_exec PUBLIC "${MOSAIC_EXEC_SECURITY_LIBRARY}")
endif()
