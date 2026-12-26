# Static decoders keep the single-AEX deployment independent of installed WIC extensions.
include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(webp
    URL https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz
    URL_HASH SHA256=e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564
    SOURCE_SUBDIR src/unused)
FetchContent_Declare(lcms
    URL https://codeload.github.com/mm2/Little-CMS/tar.gz/refs/tags/lcms2.17
    URL_HASH SHA256=6e6f6411db50e85ae8ff7777f01b2da0614aac13b7b9fcbea66dc56a1bc71418
    SOURCE_SUBDIR src/unused)
FetchContent_MakeAvailable(webp lcms)
set(WEBP_BUILD_LIBWEBPMUX OFF CACHE BOOL "")
set(WEBP_BUILD_EXTRAS OFF CACHE BOOL "")
add_subdirectory("${webp_SOURCE_DIR}" "${webp_BINARY_DIR}" EXCLUDE_FROM_ALL)
file(GLOB lcms_sources "${lcms_SOURCE_DIR}/src/*.c")
add_library(sae_lcms STATIC ${lcms_sources})
target_include_directories(sae_lcms SYSTEM PUBLIC "${lcms_SOURCE_DIR}/include")
