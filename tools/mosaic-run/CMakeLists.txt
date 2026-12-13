add_executable(mosaic_run main.cpp)
set_target_properties(mosaic_run PROPERTIES OUTPUT_NAME mosaic-run)
target_link_libraries(mosaic_run PRIVATE mosaic::runtime)
if(TARGET mosaic_legacy32)
    target_link_libraries(mosaic_run PRIVATE mosaic::legacy32 mosaic::process)
    target_compile_definitions(mosaic_run PRIVATE MOSAIC_RUN_LEGACY32=1)
endif()
mosaic_enable_warnings(mosaic_run)

# Start menu entries created by mosaic-install launch this runner directly.
mosaic_copy_runtime_dlls(mosaic_run)
mosaic_enable_long_paths(mosaic_run)
