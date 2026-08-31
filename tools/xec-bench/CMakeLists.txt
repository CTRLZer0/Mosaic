add_executable(mosaic-xec-bench main.cpp)
target_link_libraries(mosaic-xec-bench PRIVATE mosaic::exec mosaic::gpuexec)
mosaic_enable_warnings(mosaic-xec-bench)
