mosaic_add_module(mosaic_exec DEPS core loader)

# MosaicXEC is being extracted incrementally. In external mode, stop compiling
# the portable XIR implementations already owned by the standalone package and
# consume them through its public CMake target. The remaining Mosaic-specific
# gateway/runtime integration stays local until its corresponding backend layer
# has moved, avoiding a disruptive all-at-once migration.
if(MOSAIC_USE_EXTERNAL_XEC)
    get_target_property(_mosaic_exec_sources mosaic_exec SOURCES)
    list(FILTER _mosaic_exec_sources EXCLUDE REGEX
        ".*/(XIRAnalysis|XIRArtifactIdentity|XIRDataflow|XIRLiveness|XIRMemoryFootprint|XIRRegisterUsage|XECTranslationCache)\\.cpp$")
    set_property(TARGET mosaic_exec PROPERTY SOURCES "${_mosaic_exec_sources}")
    target_link_libraries(mosaic_exec PUBLIC mosaicxec::core)
endif()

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
    MOSAIC_ENABLE_EXPERIMENTAL_JIT=$<BOOL:${MOSAIC_ENABLE_EXPERIMENTAL_JIT}>
    MOSAIC_USE_EXTERNAL_XEC=$<BOOL:${MOSAIC_USE_EXTERNAL_XEC}>)

if(APPLE AND MOSAIC_ENABLE_EXPERIMENTAL_JIT)
    find_library(MOSAIC_EXEC_SECURITY_LIBRARY Security REQUIRED)
    target_link_libraries(mosaic_exec PUBLIC "${MOSAIC_EXEC_SECURITY_LIBRARY}")
endif()
