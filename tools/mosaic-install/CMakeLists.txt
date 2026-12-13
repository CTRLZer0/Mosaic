add_executable(mosaic_install main.cpp WindowsShellIntegration.cpp)
set_target_properties(mosaic_install PROPERTIES OUTPUT_NAME mosaic-install)
target_link_libraries(mosaic_install PRIVATE mosaic::installer)
if(WIN32)
    target_compile_definitions(mosaic_install PRIVATE UNICODE _UNICODE)
    target_link_libraries(mosaic_install PRIVATE ole32 shell32 advapi32 uuid user32)
endif()
mosaic_enable_warnings(mosaic_install)

# Double-clicked packages start this tool from Explorer.
mosaic_copy_runtime_dlls(mosaic_install)
mosaic_enable_long_paths(mosaic_install)
