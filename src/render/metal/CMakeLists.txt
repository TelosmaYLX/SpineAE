find_program(XCRUN xcrun REQUIRED)
find_program(XXD xxd REQUIRED)
# Xcode 26 ships the compiler separately. CPU builds never need this component.
if("$ENV{GITHUB_ACTIONS}" STREQUAL "true")
    execute_process(COMMAND "${XCRUN}" --sdk macosx metal --version
        RESULT_VARIABLE metal_status OUTPUT_QUIET ERROR_QUIET)
    if(NOT metal_status EQUAL 0)
        execute_process(COMMAND xcodebuild -downloadComponent MetalToolchain COMMAND_ERROR_IS_FATAL ANY)
    endif()
endif()
set(metallib "${CMAKE_CURRENT_BINARY_DIR}/raster.metallib")
set(SAE_METALLIB "${metallib}" PARENT_SCOPE)
set(air "${CMAKE_CURRENT_BINARY_DIR}/raster.air")
add_custom_command(OUTPUT "${metallib}.inc" BYPRODUCTS "${air}" "${metallib}"
    COMMAND "${XCRUN}" --sdk macosx metal -std=macos-metal2.4 -fno-fast-math -ffp-contract=off
            -I "${PROJECT_SOURCE_DIR}/include" -I "${PROJECT_SOURCE_DIR}/src/render"
            -c "${CMAKE_CURRENT_SOURCE_DIR}/kernel.metal" -o "${air}"
    COMMAND "${XCRUN}" --sdk macosx metallib "${air}" -o "${metallib}"
    COMMAND "${XXD}" -i -n sae_metallib "${metallib}" "${metallib}.inc"
    DEPENDS kernel.metal ../layout.h ../pixel.h ../blend.h "${PROJECT_SOURCE_DIR}/include/sae/primitives.h"
    VERBATIM)
add_library(sae_metal STATIC device.mm "${metallib}.inc")
target_include_directories(sae_metal PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(sae_metal PUBLIC sae_render "-framework Metal" "-framework Foundation")
target_compile_definitions(sae_metal PUBLIC SAE_METAL_ENABLED)
