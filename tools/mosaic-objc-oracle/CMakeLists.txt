add_executable(mosaic_objc_oracle main.mm)
set_target_properties(mosaic_objc_oracle PROPERTIES OUTPUT_NAME mosaic-objc-oracle)

find_library(MOSAIC_ORACLE_APPKIT_FRAMEWORK AppKit REQUIRED)
find_library(MOSAIC_ORACLE_FOUNDATION_FRAMEWORK Foundation REQUIRED)
target_link_libraries(mosaic_objc_oracle PRIVATE
    "${MOSAIC_ORACLE_APPKIT_FRAMEWORK}"
    "${MOSAIC_ORACLE_FOUNDATION_FRAMEWORK}")

mosaic_enable_warnings(mosaic_objc_oracle)
