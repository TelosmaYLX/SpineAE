# Only the declarations are needed. The driver is loaded on an OpenCL device setup.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(opencl_headers
    URL https://codeload.github.com/KhronosGroup/OpenCL-Headers/tar.gz/refs/tags/v2024.10.24
    URL_HASH SHA256=159f2a550592bae49859fee83d372acd152328fdf95c0dcd8b9409f8fad5db93
    SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(opencl_headers)
set(opencl_headers_SOURCE_DIR "${opencl_headers_SOURCE_DIR}" PARENT_SCOPE)
set(source "${CMAKE_CURRENT_BINARY_DIR}/raster.cl.inc")
add_custom_command(OUTPUT "${source}"
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/opencl.py" "${PROJECT_SOURCE_DIR}" "${source}"
    DEPENDS "${PROJECT_SOURCE_DIR}/tools/opencl.py" kernel.cl ../layout.h ../pixel.h ../blend.h "${PROJECT_SOURCE_DIR}/include/sae/primitives.h"
    VERBATIM)
add_library(sae_opencl STATIC device.cpp "${source}")
target_include_directories(sae_opencl SYSTEM PRIVATE "${opencl_headers_SOURCE_DIR}")
target_include_directories(sae_opencl PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(sae_opencl PUBLIC sae_render)
target_compile_definitions(sae_opencl PUBLIC SAE_OPENCL_ENABLED)
