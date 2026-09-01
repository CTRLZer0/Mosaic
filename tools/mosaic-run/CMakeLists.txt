add_executable(mosaic_run main.cpp)
set_target_properties(mosaic_run PROPERTIES OUTPUT_NAME mosaic-run)
target_link_libraries(mosaic_run PRIVATE mosaic::runtime)
mosaic_enable_warnings(mosaic_run)
