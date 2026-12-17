# Mosaic graphics backend contracts.
# Kept separate from the large unit-test manifest so backend experiments can
# evolve without producing unrelated merge conflicts in tests/unit/CMakeLists.txt.

add_executable(mosaic_graphics_backend_test
    "${CMAKE_CURRENT_LIST_DIR}/graphics_backend_test.cpp")
target_link_libraries(mosaic_graphics_backend_test PRIVATE mosaic::graphics)
add_test(NAME graphics_backend_contracts COMMAND mosaic_graphics_backend_test)

add_executable(mosaic_presentation_backend_test
    "${CMAKE_CURRENT_LIST_DIR}/presentation_backend_test.cpp")
target_link_libraries(mosaic_presentation_backend_test PRIVATE mosaic::graphics)
add_test(NAME presentation_backend_contracts COMMAND mosaic_presentation_backend_test)

add_executable(mosaic_software_scene_test
    "${CMAKE_CURRENT_LIST_DIR}/software_scene_renderer_test.cpp")
target_link_libraries(mosaic_software_scene_test PRIVATE mosaic::graphics)
add_test(NAME software_scene_renderer_contracts COMMAND mosaic_software_scene_test)
set_tests_properties(software_scene_renderer_contracts PROPERTIES
    LABELS "graphics;ui;unit;host")

add_executable(mosaic_graphics_routing_test
    "${CMAKE_CURRENT_LIST_DIR}/graphics_routing_test.cpp")
target_link_libraries(mosaic_graphics_routing_test PRIVATE mosaic::compatibility)
add_test(NAME graphics_routing_contracts COMMAND mosaic_graphics_routing_test)

# The Vulkan loader shim targets MoltenVK and the iOS pthread surface. It is
# not part of the Windows host backend, so only build the contract on Apple.
if(APPLE)
    find_package(Threads REQUIRED)
    add_executable(mosaic_vulkan_loader_test
        "${CMAKE_CURRENT_LIST_DIR}/vulkan_loader_test.cpp"
        "${CMAKE_SOURCE_DIR}/src/compatibility/shims/ios/graphics/MosaicVulkanCompat.c")
    target_include_directories(mosaic_vulkan_loader_test PRIVATE
        "${CMAKE_SOURCE_DIR}/src/graphics/include")
    target_link_libraries(mosaic_vulkan_loader_test PRIVATE
        mosaic::graphics Threads::Threads)
    add_test(NAME vulkan_loader_contracts COMMAND mosaic_vulkan_loader_test)
endif()
