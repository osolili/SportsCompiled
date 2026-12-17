cmake_minimum_required(VERSION 3.28)
project(sportscompiled_renderer LANGUAGES C CXX)

if (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The Aurora renderer project currently targets Linux.")
endif()

get_filename_component(SPORTS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(SPORTS_AURORA_SOURCE_DIR "${SPORTS_ROOT}/third_party/wiicompiled/aurora-main" CACHE PATH
    "Checkout of the Aurora revision in deps.lock")
set(SPORTS_STARTUP_PROBE_OBJECTS "" CACHE STRING "Absolute startup-probe object paths (CMake list)")
set(SPORTS_STARTUP_PROBE_OBJECT_LIST "" CACHE FILEPATH "Manifest of startup-probe object paths, one absolute path per line")
set(SPORTS_STARTUP_PROBE_SOURCES "" CACHE STRING "Additional startup-probe source paths (CMake list)")
set(SPORTS_STARTUP_PROBE_OUTPUT_NAME "startup-probe" CACHE STRING "Filename for the native runner")
set(SPORTS_WIICOMPILED_INCLUDE_DIR "${SPORTS_ROOT}/third_party/wiicompiled/runtime/include" CACHE PATH
    "WiiCompiled runtime headers used to compile the probe objects")
option(SPORTS_BUILD_AURORA_SMOKE "Build the X11 presentation smoke fixture" ON)

find_package(Git REQUIRED)
file(STRINGS "${SPORTS_ROOT}/deps.lock" lock_entries)
set(in_aurora FALSE)
foreach (entry IN LISTS lock_entries)
    if (entry STREQUAL "[aurora]")
        set(in_aurora TRUE)
    elseif (entry MATCHES "^\\[")
        set(in_aurora FALSE)
    elseif (in_aurora AND entry MATCHES "^commit = ([0-9a-f]+)$")
        set(aurora_pin "${CMAKE_MATCH_1}")
        break()
    endif()
endforeach()
if (NOT aurora_pin)
    message(FATAL_ERROR "No Aurora commit in deps.lock.")
endif()
if (NOT EXISTS "${SPORTS_AURORA_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Check out Aurora at ${aurora_pin} in ${SPORTS_AURORA_SOURCE_DIR}.")
endif()
execute_process(
    COMMAND "${GIT_EXECUTABLE}" -C "${SPORTS_AURORA_SOURCE_DIR}" rev-parse --verify HEAD
    RESULT_VARIABLE aurora_git_result
    OUTPUT_VARIABLE aurora_head
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if (NOT aurora_git_result EQUAL 0 OR NOT aurora_head STREQUAL aurora_pin)
    message(FATAL_ERROR "Expected Aurora ${aurora_pin} from deps.lock at ${SPORTS_AURORA_SOURCE_DIR}.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SPORTS_ROOT}/deps.lock")

# This graph needs the renderer, but none of Aurora's disc, peripheral, or
# test frontends. Use its Dolphin host VI: the pinned Revolution VI refers to
# a removed window API, and the startup probe has its own guest Wii VI model.
set(AURORA_ENABLE_GX ON)
set(AURORA_TARGET_RVL OFF)
set(AURORA_ENABLE_CARD OFF)
set(AURORA_ENABLE_DVD OFF)
set(AURORA_ENABLE_THP OFF)
set(AURORA_ENABLE_RMLUI OFF)
set(AURORA_ENABLE_EXAMPLES OFF)
set(AURORA_ENABLE_TESTS OFF)
set(AURORA_CACHE_USE_ZSTD OFF)
set(AURORA_DAWN_PROVIDER package CACHE STRING "Aurora Dawn provider")
set(AURORA_SDL3_PROVIDER vendor CACHE STRING "Aurora SDL3 provider")

# Keep the locked checkout pristine. Compile against one overlay so all
# translation units use the same frame buffer offsets and storage size.
set(aurora_overlay "${CMAKE_CURRENT_BINARY_DIR}/aurora-source")
file(COPY "${SPORTS_AURORA_SOURCE_DIR}/CMakeLists.txt"
          "${SPORTS_AURORA_SOURCE_DIR}/cmake" "${SPORTS_AURORA_SOURCE_DIR}/extern"
          "${SPORTS_AURORA_SOURCE_DIR}/include" "${SPORTS_AURORA_SOURCE_DIR}/lib"
     DESTINATION "${aurora_overlay}"
     PATTERN "aurora.cpp" EXCLUDE PATTERN "recording.cpp" EXCLUDE PATTERN "resources.hpp" EXCLUDE
     PATTERN "gfx/pipeline_cache.cpp" EXCLUDE
     PATTERN "gfx/frame.hpp" EXCLUDE PATTERN "webgpu/gpu.cpp" EXCLUDE
     PATTERN "gx/gx.hpp" EXCLUDE PATTERN "gx/pipeline.hpp" EXCLUDE PATTERN "gx/pipeline.cpp" EXCLUDE
     PATTERN "gx/command_processor.cpp" EXCLUDE
     PATTERN "gfx/frame.cpp" EXCLUDE PATTERN "gfx/encoding.cpp" EXCLUDE PATTERN "gx/shader.cpp" EXCLUDE
     PATTERN "gx/shader_info.cpp" EXCLUDE PATTERN "gx/regs.cpp" EXCLUDE PATTERN "dolphin/gx/GXTransform.cpp" EXCLUDE)

function(sports_patch_aurora relpath)
    get_filename_component(file "${relpath}" NAME)
    set(original "${SPORTS_AURORA_SOURCE_DIR}/lib/${relpath}")
    set(scratch "${CMAKE_CURRENT_BINARY_DIR}/patch-input")
    file(MAKE_DIRECTORY "${scratch}")
    file(COPY_FILE "${original}" "${scratch}/${file}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
    foreach(patch_name IN LISTS ARGN)
        set(patch "${CMAKE_CURRENT_LIST_DIR}/${patch_name}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${patch}")
        file(SHA256 "${scratch}/${file}" original_sha)
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${CMAKE_CURRENT_BINARY_DIR}"
                "${GIT_EXECUTABLE}" apply --no-index --whitespace=nowarn "${patch}"
            WORKING_DIRECTORY "${scratch}"
            RESULT_VARIABLE patch_result)
        file(SHA256 "${scratch}/${file}" patched_sha)
        if (NOT patch_result EQUAL 0 OR patched_sha STREQUAL original_sha)
            message(FATAL_ERROR "Could not apply ${patch_name} to pinned Aurora.")
        endif()
    endforeach()
    file(COPY_FILE "${scratch}/${file}" "${aurora_overlay}/lib/${relpath}" ONLY_IF_DIFFERENT)
endfunction()

sports_patch_aurora(aurora.cpp aurora-skip-present.patch)
sports_patch_aurora(webgpu/gpu.cpp aurora-linux-egl.patch)
sports_patch_aurora(gfx/pipeline_cache.cpp aurora-pipeline-cache-backend.patch)
configure_file(gx_word_textures.hpp "${aurora_overlay}/lib/gfx/gx_word_textures.hpp" COPYONLY)
configure_file(gx_array_upload.hpp "${aurora_overlay}/lib/gfx/gx_array_upload.hpp" COPYONLY)
configure_file(gx_vertex_input.hpp "${aurora_overlay}/lib/gfx/gx_vertex_input.hpp" COPYONLY)
configure_file(gx_matrix_layout.hpp "${aurora_overlay}/lib/gx/gx_matrix_layout.hpp" COPYONLY)
configure_file(gx_light_layout.hpp "${aurora_overlay}/lib/gx/gx_light_layout.hpp" COPYONLY)
sports_patch_aurora(gx/gx.hpp aurora-matrix-layout.patch aurora-light-layout.patch)
sports_patch_aurora(gfx/frame.cpp aurora-word-bindings.patch)
sports_patch_aurora(gfx/encoding.cpp aurora-word-upload.patch)
sports_patch_aurora(gx/shader.cpp aurora-word-shader.patch aurora-matrix-shader.patch aurora-light-shader.patch
                    aurora-vertex-shader.patch)
sports_patch_aurora(gx/command_processor.cpp aurora-draw-record.patch aurora-matrix-record.patch aurora-array-record.patch
                    aurora-vertex-record.patch)
sports_patch_aurora(gx/pipeline.hpp aurora-draw-offset.patch aurora-light-version.patch)
sports_patch_aurora(gx/pipeline.cpp aurora-draw-bind.patch)
sports_patch_aurora(gfx/recording.cpp aurora-preserve-efb.patch aurora-array-upload.patch aurora-vertex-upload.patch)
sports_patch_aurora(gfx/resources.hpp aurora-storage-budget.patch)
sports_patch_aurora(gfx/frame.hpp aurora-staging-count.patch)
sports_patch_aurora(gx/shader_info.cpp aurora-tev-components.patch aurora-matrix-uniform.patch aurora-light-uniform.patch)
sports_patch_aurora(gx/regs.cpp aurora-viewport-bias.patch aurora-light-mask.patch)
sports_patch_aurora(dolphin/gx/GXTransform.cpp aurora-gx-viewport-bias.patch)

# Prebuilt Dawn's imported target can depend on Threads::Threads. Define it
# here so it remains visible from both the app and nested Aurora scopes.
find_package(Threads REQUIRED)
add_subdirectory("${aurora_overlay}" aurora EXCLUDE_FROM_ALL)

# The pinned static archives call across core, GX and VI in both directions;
# their declared link interfaces don't express those cycles or the renderer's
# VI references. Rescan them as a unit without editing upstream.
add_library(sports_aurora INTERFACE)
target_link_libraries(sports_aurora INTERFACE "$<LINK_GROUP:RESCAN,aurora::gx,aurora::core,aurora::vi>")

if (SPORTS_BUILD_AURORA_SMOKE)
    find_package(X11 REQUIRED)
    add_executable(aurora-smoke aurora_smoke.cpp)
    target_compile_features(aurora-smoke PRIVATE cxx_std_20)
    target_link_libraries(aurora-smoke PRIVATE sports_aurora X11::X11 PNG::PNG)
endif()

set(probe_objects ${SPORTS_STARTUP_PROBE_OBJECTS})
if (SPORTS_STARTUP_PROBE_OBJECT_LIST)
    if (NOT EXISTS "${SPORTS_STARTUP_PROBE_OBJECT_LIST}")
        message(FATAL_ERROR "Startup-probe object manifest not found: ${SPORTS_STARTUP_PROBE_OBJECT_LIST}")
    endif()
    file(STRINGS "${SPORTS_STARTUP_PROBE_OBJECT_LIST}" manifest_objects)
    if (NOT manifest_objects)
        message(FATAL_ERROR "Startup-probe object manifest is empty: ${SPORTS_STARTUP_PROBE_OBJECT_LIST}")
    endif()
    list(APPEND probe_objects ${manifest_objects})
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SPORTS_STARTUP_PROBE_OBJECT_LIST}")
endif()

if (probe_objects)
    foreach (object IN LISTS probe_objects)
        if (NOT IS_ABSOLUTE "${object}" OR NOT EXISTS "${object}" OR NOT object MATCHES "\\.o$")
            message(FATAL_ERROR "Expected an existing absolute startup-probe .o path: ${object}")
        endif()
    endforeach()
    # Native probe links can contain thousands of generated objects.
    set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON)
    add_executable(startup-probe ${probe_objects} ${SPORTS_STARTUP_PROBE_SOURCES})
    set_target_properties(startup-probe PROPERTIES LINKER_LANGUAGE CXX OUTPUT_NAME "${SPORTS_STARTUP_PROBE_OUTPUT_NAME}")
    target_compile_features(startup-probe PRIVATE cxx_std_20)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
        target_compile_definitions(startup-probe PRIVATE MKW_GUEST_FLAT_FIXED_PAGE_SIZE=1)
    endif()
    target_include_directories(startup-probe PRIVATE
        "${SPORTS_ROOT}/runtime" "${SPORTS_WIICOMPILED_INCLUDE_DIR}")
    target_link_libraries(startup-probe PRIVATE sports_aurora)
    target_link_options(startup-probe PRIVATE "LINKER:--gc-sections,-z,noexecstack")
endif()
