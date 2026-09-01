add_executable(mosaic_aot_tool main.cpp)
set_target_properties(mosaic_aot_tool PROPERTIES OUTPUT_NAME mosaic-aot)
target_link_libraries(mosaic_aot_tool PRIVATE mosaic::aot)
mosaic_enable_warnings(mosaic_aot_tool)
