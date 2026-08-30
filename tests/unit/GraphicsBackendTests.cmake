# Mosaic graphics backend contracts.
# Kept separate from the large unit-test manifest so backend experiments can
# evolve without producing unrelated merge conflicts in tests/unit/CMakeLists.txt.

add_executable(mosaic_graphics_backend_test
    "${CMAKE_CURRENT_LIST_DIR}/graphics_backend_test.cpp")
target_link_libraries(mosaic_graphics_backend_test PRIVATE mosaic::graphics)
add_test(NAME graphics_backend_contracts COMMAND mosaic_graphics_backend_test)
