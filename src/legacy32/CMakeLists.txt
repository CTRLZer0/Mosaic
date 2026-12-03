find_package(ZLIB REQUIRED)
find_package(SQLite3 REQUIRED)
mosaic_add_module(mosaic_legacy32 DEPS core loader vfs appkit objc platform nib)
target_link_libraries(mosaic_legacy32 PUBLIC
    ZLIB::ZLIB SQLite::SQLite3 Mosaic::DependencyEngine)

if(APPLE)
    find_library(MOSAIC_LEGACY32_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    target_link_libraries(mosaic_legacy32 PUBLIC "${MOSAIC_LEGACY32_FOUNDATION_FRAMEWORK}")
endif()
if(MOSAIC_ENABLE_LEGACY32_DBT)
    target_link_libraries(mosaic_legacy32 PUBLIC dynarmic)
    target_compile_definitions(mosaic_legacy32 PUBLIC MOSAIC_LEGACY32_DYNARMIC=1)
endif()
