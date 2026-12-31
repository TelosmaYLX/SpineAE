# Keep discovery separate (AEgx at startup, eFKT for rendering). The importer
# and panel must work before an effect is applied. Only the entry points are split.
set(package "${dist}/SpineAE")
set(frameworks "${package}/SpineAE.plugin/Contents/Frameworks")
set(SAE_SIGN_IDENTITY "-" CACHE STRING "macOS code signing identity (- for local ad hoc signing)")
find_program(XCRUN xcrun REQUIRED)
find_program(CODESIGN codesign REQUIRED)
# CTest and the extracted ZIP must match the same build, including CPU-only builds.
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shared/metal-library.txt" CONTENT "${SAE_METALLIB}")
# A generator expression keeps multi-config generators from inserting an extra
# Debug/Release directory between the bundle and its Mach-O files.
set_target_properties(SpineAECore PROPERTIES LIBRARY_OUTPUT_DIRECTORY "$<1:${frameworks}>"
    BUILD_WITH_INSTALL_NAME_DIR YES INSTALL_NAME_DIR "@rpath" SKIP_BUILD_RPATH YES)
target_link_options(SpineAECore PRIVATE "LINKER:-exported_symbol,_saeStart" "LINKER:-exported_symbol,_saeDispatch"
    "$<$<CONFIG:Release>:LINKER:-dead_strip>")
# Remove private symbols before signing. Keep debug and profiling builds intact.
add_custom_command(TARGET SpineAECore POST_BUILD
    COMMAND "$<$<CONFIG:Release>:${XCRUN};strip;-x;$<TARGET_FILE:SpineAECore>>"
    COMMAND "${CODESIGN}" --force --sign "${SAE_SIGN_IDENTITY}" "$<TARGET_FILE:SpineAECore>"
    COMMAND_EXPAND_LISTS VERBATIM)

function(sae_bundle name type folder rpath)
    set(bundle "${package}/${name}.plugin")
    set(contents "${bundle}/Contents")
    set(resource "${contents}/Resources/${name}.rsrc")
    set(pipl "${CMAKE_CURRENT_SOURCE_DIR}/${folder}/plugin.r")
    set(expanded "${CMAKE_CURRENT_BINARY_DIR}/${name}.r")
    configure_file(Info.plist.in "${contents}/Info.plist" @ONLY)
    file(CONFIGURE OUTPUT "${contents}/PkgInfo" CONTENT "${type}FXTC")
    # Rez doesn't resolve relative includes like ../shared/pipl.h against the
    # source file. Expand the same .r and generated headers as the Windows build.
    add_custom_command(OUTPUT "${resource}" BYPRODUCTS "${expanded}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${contents}/Resources"
        COMMAND "${XCRUN}" --sdk macosx clang -arch "${mac_arch}" -E -P -x c
            $<$<BOOL:${SAE_GPU}>:-DSAE_GPU_ENABLED=1>
            -I "${AE_SDK}/Headers" -I "${AE_SDK}/Resources" -I "${CMAKE_CURRENT_BINARY_DIR}"
            "${pipl}" -o "${expanded}"
        COMMAND "${XCRUN}" --sdk macosx Rez -useDF "${expanded}" -o "${resource}"
        DEPENDS "${pipl}" shared/pipl.h "${CMAKE_CURRENT_BINARY_DIR}/shared/version.h"
            "${AE_SDK}/Resources/AE_General.r" "${AE_SDK}/Headers/AEConfig.h" "${AE_SDK}/Headers/AE_EffectVers.h"
        COMMAND_EXPAND_LISTS VERBATIM)
    add_library(${name} MODULE "${folder}/entry.cpp" "${resource}")
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(${name} PRIVATE SpineAECore sae_sdk)
    set_target_properties(${name} PROPERTIES PREFIX "" SUFFIX "" OUTPUT_NAME "${name}"
        LIBRARY_OUTPUT_DIRECTORY "$<1:${contents}/MacOS>"
        BUILD_WITH_INSTALL_RPATH YES INSTALL_RPATH "@loader_path/${rpath}"
        LINK_DEPENDS "${resource};${contents}/Info.plist;${contents}/PkgInfo")
    add_custom_command(TARGET ${name} POST_BUILD
        COMMAND "${CODESIGN}" --force --sign "${SAE_SIGN_IDENTITY}" "${bundle}"
        COMMAND "${CODESIGN}" --verify --strict "${bundle}" VERBATIM)
endfunction()

sae_bundle(SpineAE eFKT effect "../Frameworks")
sae_bundle(SpineAEConsole AEgx console "../../../SpineAE.plugin/Contents/Frameworks")
add_dependencies(SpineAE SpineAEConsole)
