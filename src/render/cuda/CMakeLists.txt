set(cuda_deps "${CMAKE_BINARY_DIR}/cuda/nvidia")
find_path(SAE_CUDA_HEADERS cuda.h HINTS "$ENV{CUDA_PATH}/include" "${cuda_deps}/cuda_runtime/include")
find_file(SAE_NVRTC nvrtc64_120_0.dll HINTS "$ENV{CUDA_PATH}/bin" "${cuda_deps}/cuda_nvrtc/bin")
if(NOT SAE_NVRTC OR NOT SAE_CUDA_HEADERS)
    message(FATAL_ERROR "Run python -m pip install --no-deps --require-hashes -r tools/cuda-requirements.txt --target build/cuda (or configure SAE_CUDA=OFF)")
endif()
set(ptx "${CMAKE_CURRENT_BINARY_DIR}/raster.ptx.inc")
add_custom_command(OUTPUT "${ptx}"
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/ptx.py" "${SAE_NVRTC}" "${PROJECT_SOURCE_DIR}" "${ptx}"
    DEPENDS "${PROJECT_SOURCE_DIR}/tools/ptx.py" kernel.cu ../pixel.h ../blend.h "${PROJECT_SOURCE_DIR}/include/sae/primitives.h"
    VERBATIM)
add_library(sae_cuda STATIC device.cpp driver.cpp "${ptx}")
target_include_directories(sae_cuda SYSTEM PRIVATE "${SAE_CUDA_HEADERS}")
target_include_directories(sae_cuda PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(sae_cuda PUBLIC sae_render)
target_compile_definitions(sae_cuda PUBLIC SAE_CUDA_ENABLED)
