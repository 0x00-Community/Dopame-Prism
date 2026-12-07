cmake_minimum_required(VERSION 3.20)
project(dopame_editor_worker VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")

# Clang before 20 (no CWG 2137) turns Json x = {y} into a copy of y instead of a one-element array, so commits with a
# single operation fail and nothing warns (docs/native.md 6.80).
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 20)
  message(FATAL_ERROR "clang ${CMAKE_CXX_COMPILER_VERSION} is too old for the worker: use clang 20 or newer, or GCC")
endif()

find_package(Threads REQUIRED)
find_package(ZLIB)

add_compile_options(-Wall -Wextra -Werror -ffp-contract=off)

option(EDITOR_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
if(EDITOR_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-Wno-pass-failed -fsanitize-ignorelist=${CMAKE_CURRENT_SOURCE_DIR}/sanitize-ignorelist.txt)
  else()
    # GCC has no ignorelist, so the stb_image_write shift the list covers is excluded by its check instead.
    add_compile_options(-fno-sanitize=shift-base)
  endif()
  add_link_options(-fsanitize=address,undefined)
endif()

option(EDITOR_FUZZ "Build editor-fuzz, the coverage-guided parser fuzzer (needs EDITOR_SANITIZE and clang, docs/native.md 12)"
       OFF)
if(EDITOR_FUZZ)
  if(NOT EDITOR_SANITIZE OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "EDITOR_FUZZ needs EDITOR_SANITIZE=ON and clang")
  endif()
  add_compile_options(-fsanitize-coverage=inline-8bit-counters)
endif()

file(GLOB EDITOR_LCMS2_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lcms2/src/*.c)
list(FILTER EDITOR_LCMS2_SOURCES EXCLUDE REGEX "/\\._[^/]*$")
add_library(editor_lcms2 STATIC ${EDITOR_LCMS2_SOURCES})
target_include_directories(editor_lcms2 SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lcms2/include)
target_include_directories(editor_lcms2 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lcms2/src)
target_compile_options(editor_lcms2 PRIVATE -w)
set_target_properties(editor_lcms2 PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)

add_library(editor_base STATIC
  src/base/scratch.cpp
  src/base/durable.cpp
  src/base/mapped_file.cpp
  src/base/memory.cpp
  src/base/sha256.cpp
  src/base/crc32c.cpp
  src/base/status.cpp
  src/base/text_encoding.cpp
  src/base/tile_store.cpp
  src/scheduler/thread_pool.cpp
  src/host/frame.cpp
)
target_include_directories(editor_base PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(editor_base SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_definitions(editor_base PUBLIC EDITOR_WORKER_VERSION="${PROJECT_VERSION}")
target_link_libraries(editor_base PUBLIC Threads::Threads)

add_library(editor_model STATIC
  src/model/adjust.cpp
  src/model/blend_mode.cpp
  src/model/gradient.cpp
  src/model/layer_style.cpp
  src/model/mask.cpp
)
target_link_libraries(editor_model PUBLIC editor_base)

add_library(editor_color STATIC
  src/color/color_convert.cpp
  src/color/color_profile.cpp
  src/color/proof_lut.cpp
)
target_link_libraries(editor_color PUBLIC editor_base PRIVATE editor_lcms2)

add_library(editor_ops STATIC
  src/operators/adjust/adjust.cpp
  src/operators/adjust/adjust_auto.cpp
  src/operators/composite/blend.cpp
  src/operators/paint/brush.cpp
  src/operators/paint/brush_heal.cpp
  src/operators/paint/brush_replace.cpp
  src/operators/paint/retouch.cpp
  src/operators/adjust/match_color.cpp
  src/operators/adjust/curve.cpp
  src/operators/paint/brush_smudge.cpp
  src/operators/composite/composite.cpp
  src/operators/paint/content_aware.cpp
  src/operators/paint/content_aware_match.cpp
  src/operators/paint/content_aware_patch.cpp
  src/operators/style/effects.cpp
  src/operators/style/effects_update.cpp
  src/operators/paint/erase.cpp
  src/operators/style/fill_layer.cpp
  src/operators/filter/filter.cpp
  src/operators/filter/filter_blur.cpp
  src/operators/filter/filter_deep.cpp
  src/operators/filter/filter_tone.cpp
  src/operators/filter/filter_art.cpp
  src/operators/filter/filter_pixelate.cpp
  src/operators/filter/filter_lens.cpp
  src/operators/filter/focus_area.cpp
  src/operators/filter/filter_distort.cpp
  src/operators/filter/filter_other.cpp
  src/operators/filter/filter_render.cpp
  src/operators/filter/filter_stylize.cpp
  src/operators/filter/filter_video.cpp
  src/operators/filter/filter_lighting.cpp
  src/operators/filter/filter_extra.cpp
  src/operators/geometry/perspective_warp.cpp
  src/operators/geometry/align.cpp
  src/operators/filter/blend_stack.cpp
  src/operators/filter/stack_mode.cpp
  src/operators/filter/palette.cpp
  src/operators/filter/bitmap_mode.cpp
  src/operators/filter/render_tree.cpp
  src/operators/segment/find_photos.cpp
  src/operators/segment/edge_map.cpp
  src/operators/filter/exposure_fusion.cpp
  src/operators/paint/flood.cpp
  src/operators/paint/gradient.cpp
  src/operators/selection/layer_mask.cpp
  src/operators/geometry/liquify.cpp
  src/operators/geometry/seam_carve.cpp
  src/operators/selection/mask.cpp
  src/operators/selection/mask_lut.cpp
  src/operators/selection/mask_transform.cpp
  src/operators/segment/max_flow.cpp
  src/operators/paint/move_pixels.cpp
  src/operators/composite/overflow.cpp
  src/operators/segment/quick_select.cpp
  src/operators/segment/grabcut.cpp
  src/operators/composite/raster_ops.cpp
  src/operators/geometry/resize.cpp
  src/operators/geometry/resample_rows.cpp
  src/operators/geometry/rotate.cpp
  src/operators/selection/selection.cpp
  src/operators/selection/selection_feather.cpp
  src/operators/selection/selection_modify.cpp
  src/operators/selection/selection_refine.cpp
  src/operators/selection/selection_area.cpp
  src/operators/selection/selection_shape.cpp
  src/operators/style/shape.cpp
  src/operators/style/smart_object.cpp
  src/operators/geometry/transform.cpp
  src/operators/stitch/features.cpp
  src/operators/stitch/registration.cpp
  src/operators/stitch/bundle.cpp
  src/operators/stitch/projection.cpp
  src/operators/stitch/compose.cpp
  src/operators/stitch/blend.cpp
  src/operators/stitch/photomerge.cpp
)
target_link_libraries(editor_ops PUBLIC editor_model editor_base)
# The vectorize(enable) hints in these files cover loops that call libm; whether those calls vectorize depends on the
# target's vector maths library and the clang version (docs/native.md 6.80), so a missed hint is not an error.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  set_source_files_properties(src/operators/composite/composite.cpp src/operators/paint/gradient.cpp PROPERTIES COMPILE_OPTIONS
                              -Wno-pass-failed)
endif()

add_library(editor_io STATIC
  src/assets/store/asset_store.cpp
  src/assets/codecs/compression.cpp
  src/assets/codecs/gif_write.cpp
  src/assets/codecs/raster_formats.cpp
  src/assets/codecs/tiff_read.cpp
  src/assets/codecs/pnm_codec.cpp
  src/assets/codecs/raw_codec.cpp
  src/assets/codecs/tga_codec.cpp
  src/assets/codecs/image_codec.cpp
  src/assets/store/journal.cpp
  src/assets/store/wal_frame.cpp
  src/assets/codecs/png_codec.cpp
  src/assets/psd/psd_descriptor.cpp
  src/assets/psd/psd_filter_effects.cpp
  src/assets/psd/psd_read.cpp
  src/assets/psd/psd_write.cpp
)
target_link_libraries(editor_io PUBLIC editor_base)
if(ZLIB_FOUND)
  target_link_libraries(editor_io PUBLIC ZLIB::ZLIB)
  target_compile_definitions(editor_io PRIVATE EDITOR_HAVE_ZLIB=1)
  message(STATUS "editor_io: parallel PNG encoder with zlib ${ZLIB_VERSION_STRING}")
else()
  message(STATUS "editor_io: zlib not found, PNG export falls back to stb_image_write")
endif()

option(EDITOR_TEXT "Shape and rasterise text in the worker with HarfBuzz and FreeType (docs/native.md 6.77)" ON)
option(EDITOR_TEXT_STATIC "Prefer static HarfBuzz / FreeType archives and link their private dependencies" ON)
option(EDITOR_HARFBUZZ_SOURCE "Build HarfBuzz from its pinned release instead of using the system library (docs/native.md 6.80)"
       ${APPLE})
set(EDITOR_HARFBUZZ_VERSION 15.2.0)
set(EDITOR_HARFBUZZ_SHA256 e2ec49090744383cdbe7df808c1cedaafba06a97be8dc4211fe546ba585f12cb)
if(EDITOR_TEXT)
  set(EDITOR_SAVED_SUFFIXES ${CMAKE_FIND_LIBRARY_SUFFIXES})
  if(EDITOR_TEXT_STATIC)
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a ${CMAKE_FIND_LIBRARY_SUFFIXES})
  endif()
  if(EDITOR_HARFBUZZ_SOURCE)
    include(FetchContent)
    FetchContent_Declare(editor_harfbuzz
      URL https://github.com/harfbuzz/harfbuzz/releases/download/${EDITOR_HARFBUZZ_VERSION}/harfbuzz-${EDITOR_HARFBUZZ_VERSION}.tar.xz
      URL_HASH SHA256=${EDITOR_HARFBUZZ_SHA256}
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SOURCE_SUBDIR no-cmake-build)
    FetchContent_MakeAvailable(editor_harfbuzz)
    add_library(editor_harfbuzz STATIC ${editor_harfbuzz_SOURCE_DIR}/src/harfbuzz.cc)
    target_compile_options(editor_harfbuzz PRIVATE -w -fno-exceptions -fno-rtti)
    set(HARFBUZZ_INCLUDE_DIR ${editor_harfbuzz_SOURCE_DIR}/src)
    set(HARFBUZZ_LIBRARY editor_harfbuzz)
    message(STATUS "editor_text: HarfBuzz ${EDITOR_HARFBUZZ_VERSION} built from source (no graphite2, glib or ICU)")
  else()
    find_path(HARFBUZZ_INCLUDE_DIR hb.h PATH_SUFFIXES harfbuzz REQUIRED)
    find_library(HARFBUZZ_LIBRARY harfbuzz REQUIRED)
  endif()
  if(EDITOR_TEXT_STATIC AND NOT EDITOR_HARFBUZZ_SOURCE AND NOT HARFBUZZ_LIBRARY MATCHES "\\.a$")
    message(STATUS "editor_text: no static HarfBuzz, linking HarfBuzz and FreeType as shared libraries")
    set(EDITOR_TEXT_STATIC OFF)
    set(CMAKE_FIND_LIBRARY_SUFFIXES ${EDITOR_SAVED_SUFFIXES})
  endif()
  find_package(Freetype REQUIRED)
  add_library(editor_text STATIC
    src/text/features.cpp
    src/text/font_catalog.cpp
    src/text/font_name.cpp
    src/text/font_source.cpp
    src/text/layout.cpp
    src/text/layout_path.cpp
    src/text/layout_vertical.cpp
    src/text/line_break.cpp
    src/text/path_geometry.cpp
    src/text/raster.cpp
    src/text/shape.cpp
  )
  target_include_directories(editor_text SYSTEM PRIVATE ${HARFBUZZ_INCLUDE_DIR} ${FREETYPE_INCLUDE_DIRS})
  target_link_libraries(editor_text PUBLIC editor_base PRIVATE ${HARFBUZZ_LIBRARY} ${FREETYPE_LIBRARIES})
  if(EDITOR_TEXT_STATIC)
    set(EDITOR_TEXT_DEPS png16 brotlidec brotlicommon bz2)
    if(NOT EDITOR_HARFBUZZ_SOURCE)
      list(APPEND EDITOR_TEXT_DEPS graphite2)
    endif()
    foreach(dep ${EDITOR_TEXT_DEPS})
      find_library(EDITOR_TEXT_DEP_${dep} ${dep})
      if(EDITOR_TEXT_DEP_${dep})
        target_link_libraries(editor_text PRIVATE ${EDITOR_TEXT_DEP_${dep}})
      endif()
    endforeach()
    if(ZLIB_FOUND)
      target_link_libraries(editor_text PRIVATE ZLIB::ZLIB)
    endif()
  endif()
  if(APPLE)
    find_library(EDITOR_TEXT_HVF hvf)
    if(EDITOR_TEXT_HVF)
      target_link_libraries(editor_text PRIVATE ${EDITOR_TEXT_HVF})
    endif()
    target_link_libraries(editor_text PRIVATE "-framework CoreText" "-framework CoreFoundation" "-framework CoreGraphics"
                                              "-framework ApplicationServices")
  else()
    find_package(Fontconfig)
    if(Fontconfig_FOUND)
      target_link_libraries(editor_text PRIVATE Fontconfig::Fontconfig)
      target_compile_definitions(editor_text PRIVATE EDITOR_HAVE_FONTCONFIG=1)
    else()
      message(WARNING "editor_text: fontconfig not found, system fonts resolve only from /usr/share/fonts")
    endif()
  endif()
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${EDITOR_SAVED_SUFFIXES})
  message(STATUS "editor_text: HarfBuzz ${HARFBUZZ_LIBRARY}, FreeType ${FREETYPE_LIBRARIES}")
else()
  add_library(editor_text STATIC src/text/font_name.cpp src/text/path_geometry.cpp src/text/text_disabled.cpp)
  target_link_libraries(editor_text PUBLIC editor_base)
  message(STATUS "editor_text: disabled (EDITOR_TEXT=OFF); text.layout and pixel-less text ops are UNSUPPORTED")
endif()

add_library(editor_document STATIC
  src/document/args/adjust_args.cpp
  src/document/duotone.cpp
  src/document/args/args.cpp
  src/document/args/asset_args.cpp
  src/document/document.cpp
  src/document/kernel/document_table.cpp
  src/document/args/blend_if_args.cpp
  src/document/args/fill_layer_args.cpp
  src/document/args/filter_args.cpp
  src/document/args/gradient_args.cpp
  src/document/kernel/history.cpp
  src/document/history_memory.cpp
  src/document/kernel/kernel.cpp
  src/document/kernel/kernel_history.cpp
  src/document/layer_tree.cpp
  src/document/path.cpp
  src/document/psd/psd_document.cpp
  src/document/psd_kept.cpp
  src/document/psd/psd_filters.cpp
  src/document/psd/psd_smart.cpp
  src/document/psd/psd_engine_data.cpp
  src/document/psd/psd_text.cpp
  src/document/psd/psd_text_frames.cpp
  src/document/psd/psd_text_write.cpp
  src/document/psd/psd_layers.cpp
  src/document/kernel/read_cache.cpp
  src/document/kernel/readers.cpp
  src/document/kernel/readers_proof.cpp
  src/document/kernel/exporters.cpp
  src/document/kernel/persistence.cpp
  src/document/kernel/recovery.cpp
  src/document/kernel/request_stamps.cpp
  src/document/kernel/journal_replay.cpp
  src/document/kernel/journal_restore.cpp
  src/document/kernel/journal_layout.cpp
  src/document/kernel/receipts.cpp
  src/document/args/shape_args.cpp
  src/document/args/style_args.cpp
  src/document/args/text_args.cpp
  src/document/kernel/transaction.cpp
  src/document/vector_mask.cpp
  src/document/ops/calc_ops.cpp
  src/document/ops/channel_ops.cpp
  src/document/ops/color_ops.cpp
  src/document/ops/deep_ops.cpp
  src/document/ops/geometry_ops.cpp
  src/document/ops/layer_merge_ops.cpp
  src/document/ops/layer_geometry.cpp
  src/document/ops/layer_ops.cpp
  src/document/ops/layer_tree_ops.cpp
  src/document/ops/mask_ops.cpp
  src/document/ops/op_context.cpp
  src/document/ops/op_precision.cpp
  src/document/precision_chain.cpp
  src/document/ops/paint_ops.cpp
  src/document/ops/path_ops.cpp
  src/document/ops/registry.cpp
  src/document/ops/selection_ops.cpp
  src/document/ops/object_ops.cpp
  src/document/ops/shape_ops.cpp
  src/document/ops/smart_ops.cpp
  src/document/ops/text_ops.cpp
)
target_link_libraries(editor_document PUBLIC editor_model editor_color editor_ops editor_io editor_text)

add_library(editor_service STATIC
  src/worker/service.cpp
  src/worker/request_digest.cpp
  src/worker/methods/assets.cpp
  src/worker/methods/document.cpp
  src/worker/methods/edit.cpp
  src/worker/methods/export.cpp
  src/worker/methods/journal.cpp
  src/worker/methods/proof.cpp
  src/worker/methods/read.cpp
  src/worker/methods/text.cpp
)
target_link_libraries(editor_service PUBLIC editor_document)

set(EDITOR_LAYER_STUB ${CMAKE_CURRENT_BINARY_DIR}/layer_check_main.cpp)
file(WRITE ${EDITOR_LAYER_STUB} "int main() { return 0; }\n")
foreach(layer base color ops io text document service)
  add_executable(editor_layer_check_${layer} ${EDITOR_LAYER_STUB})
  target_link_libraries(editor_layer_check_${layer} PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,editor_${layer}>")
endforeach()
target_link_libraries(editor_layer_check_color PRIVATE editor_base)
target_link_libraries(editor_layer_check_ops PRIVATE editor_model editor_base)
target_link_libraries(editor_layer_check_io PRIVATE editor_base)
target_link_libraries(editor_layer_check_text PRIVATE editor_base)
target_link_libraries(editor_layer_check_document PRIVATE editor_model editor_color editor_ops editor_io editor_text)
target_link_libraries(editor_layer_check_service PRIVATE editor_document)

set(EDITOR_MODEL_CHECK ${CMAKE_CURRENT_BINARY_DIR}/model_check)
file(MAKE_DIRECTORY ${EDITOR_MODEL_CHECK}/include/editor)
foreach(dir base scheduler host color model document)
  file(CREATE_LINK ${CMAKE_CURRENT_SOURCE_DIR}/include/editor/${dir} ${EDITOR_MODEL_CHECK}/include/editor/${dir} SYMBOLIC)
endforeach()
file(GLOB EDITOR_MODEL_HEADERS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/include/editor/model/*.hpp)
list(FILTER EDITOR_MODEL_HEADERS EXCLUDE REGEX "/\\._[^/]*$")
set(EDITOR_MODEL_CHECK_SOURCES)
foreach(header ${EDITOR_MODEL_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/include/editor/document/document.hpp)
  file(RELATIVE_PATH rel ${CMAKE_CURRENT_SOURCE_DIR}/include ${header})
  string(REPLACE "/" "_" stem ${rel})
  string(REPLACE ".hpp" ".cpp" stem ${stem})
  file(CONFIGURE OUTPUT ${EDITOR_MODEL_CHECK}/${stem} CONTENT "#include \"${rel}\"\n")
  list(APPEND EDITOR_MODEL_CHECK_SOURCES ${EDITOR_MODEL_CHECK}/${stem})
endforeach()
add_library(editor_layer_check_model_headers OBJECT ${EDITOR_MODEL_CHECK_SOURCES})
target_include_directories(editor_layer_check_model_headers PRIVATE ${EDITOR_MODEL_CHECK}/include)
target_include_directories(editor_layer_check_model_headers SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
add_executable(editor_layer_check_model ${EDITOR_LAYER_STUB} $<TARGET_OBJECTS:editor_layer_check_model_headers>)
target_link_libraries(editor_layer_check_model PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,editor_model>" editor_base)

add_executable(editor-worker src/worker/main.cpp)
target_link_libraries(editor-worker PRIVATE editor_service)

add_executable(editor-bench bench/bench.cpp bench/photomerge_bench.cpp)
target_link_libraries(editor-bench PRIVATE editor_service)
target_include_directories(editor-bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/support)

enable_testing()

add_executable(editor_tests
  tests/support/test_main.cpp
  tests/support/alloc_fault.cpp
  tests/support/fault_points.cpp
  tests/document/kernel/test_kill_points.cpp
  tests/document/kernel/test_journal_durability.cpp
  tests/base/test_handles.cpp
  tests/base/test_scratch.cpp
  tests/base/test_sha256.cpp
  tests/base/test_crc32c.cpp
  tests/assets/store/test_wal_frame.cpp
  tests/color/test_color.cpp
  tests/color/test_proof.cpp
  tests/document/test_deep.cpp
  tests/document/test_deep_write_mask.cpp
  tests/document/test_precision_reference.cpp
  tests/document/test_op_precision.cpp
  tests/document/test_precision_batch2.cpp
  tests/document/test_export_precision.cpp
  tests/operators/paint/test_content_aware.cpp
  tests/operators/paint/test_remove.cpp
  tests/operators/selection/test_matting.cpp
  tests/document/test_color_service.cpp
  tests/base/test_tiles.cpp
  tests/operators/paint/test_brush.cpp
  tests/operators/composite/test_blend.cpp
  tests/document/test_blend_if.cpp
  tests/operators/composite/test_ops.cpp
  tests/operators/paint/test_fill.cpp
  tests/operators/geometry/test_resize.cpp
  tests/operators/geometry/test_transform.cpp
  tests/service/test_service.cpp
  tests/service/test_jobs.cpp
  tests/service/test_determinism.cpp
  tests/operators/selection/test_selection.cpp
  tests/operators/selection/test_selection_area.cpp
  tests/operators/segment/test_quick_select.cpp
  tests/operators/segment/test_grabcut.cpp
  tests/document/test_object_service.cpp
  tests/document/test_selection_service.cpp
  tests/operators/adjust/test_adjust.cpp
  tests/operators/adjust/test_adjust_channels.cpp
  tests/operators/selection/test_mask.cpp
  tests/document/test_mask_service.cpp
  tests/document/test_text.cpp
  tests/document/test_text_path_ops.cpp
  tests/text/test_text_features.cpp
  tests/text/test_text_fonts.cpp
  tests/text/test_text_layout.cpp
  tests/text/test_text_path.cpp
  tests/assets/codecs/test_png.cpp
  tests/assets/codecs/test_tga.cpp
  tests/assets/codecs/test_pnm.cpp
  tests/assets/codecs/test_raw.cpp
  tests/assets/store/test_assets.cpp
  tests/assets/codecs/test_orientation.cpp
  tests/operators/filter/test_filter.cpp
  tests/assets/psd/test_psd.cpp
  tests/assets/psd/test_psb.cpp
  tests/document/psd/test_psd_layers.cpp
  tests/document/test_knockout.cpp
  tests/document/psd/test_psd_masks.cpp
  tests/document/psd/test_psd_kept.cpp
  tests/document/psd/test_psd_smart.cpp
  tests/document/psd/test_psd_smart_filters.cpp
  tests/document/psd/test_psd_text.cpp
  tests/document/psd/test_psd_text_path.cpp
  tests/document/psd/test_psd_text_keep.cpp
  tests/document/psd/test_psd_stream.cpp
  tests/document/kernel/test_recovery.cpp
  tests/document/kernel/test_wal_framing.cpp
  tests/document/kernel/test_history_precision.cpp
  tests/document/kernel/test_receipts.cpp
  tests/document/kernel/test_request_keys.cpp
  tests/service/test_request_digest.cpp
  tests/document/test_adjust_layers.cpp
  tests/document/test_styles.cpp
  tests/document/test_shapes.cpp
  tests/document/test_smart.cpp
  tests/document/test_smart_filter_stack.cpp
  tests/operators/geometry/test_liquify.cpp
  tests/operators/geometry/test_seam_carve.cpp
  tests/document/test_locks.cpp
  tests/document/test_channels.cpp
  tests/document/test_history_memory.cpp
  tests/document/test_adjust_more.cpp
  tests/document/test_adjust_matrix.cpp
  tests/document/test_paths.cpp
  tests/document/test_select_modify.cpp
  tests/document/test_select_mask.cpp
  tests/document/test_transform_selection.cpp
  tests/document/test_fill_layers.cpp
  tests/document/test_groups.cpp
  tests/document/test_artboards.cpp
  tests/document/test_vector_mask.cpp
  tests/document/kernel/test_uniform_reads.cpp
  tests/document/ops/test_op_keys.cpp
  tests/document/ops/test_op_sweep.cpp
  tests/operators/filter/test_filter_video.cpp
  tests/operators/filter/test_filter_extra.cpp
  tests/operators/geometry/test_perspective_warp.cpp
  tests/operators/stitch/test_photomerge.cpp
  tests/operators/segment/test_find_photos.cpp
  tests/support/test_worker_process.cpp
  tests/assets/test_hostile.cpp
  tests/operators/composite/test_depth_props.cpp
  tests/fuzz/fuzz_targets.cpp
  tests/service/test_faults.cpp
  tests/support/durable_ledger.cpp
  tests/base/test_durable_ledger.cpp
  tests/document/kernel/test_power_loss.cpp
  tests/document/kernel/test_durability_matrix.cpp
  tests/document/kernel/test_journal_cutover.cpp
)
target_link_libraries(editor_tests PRIVATE editor_service)
target_include_directories(editor_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/support)
if(EDITOR_TEXT)
  target_sources(editor_tests PRIVATE tests/text/test_text_faults.cpp)
  target_include_directories(editor_tests SYSTEM PRIVATE ${HARFBUZZ_INCLUDE_DIR} ${FREETYPE_INCLUDE_DIRS})
endif()
if(ZLIB_FOUND)
  target_compile_definitions(editor_tests PRIVATE EDITOR_HAVE_ZLIB=1)
endif()
# Fault points (docs/native.md 6.101, 6.114): these five sources are compiled a second time with EDITOR_FAULT_POINTS into
# editor_tests only. Their objects define every symbol the archive members define, so the linker never pulls the
# release members into editor_tests, and editor-worker and editor-bench never contain the hooks.
add_library(editor_fault_points OBJECT
  src/assets/store/journal.cpp
  src/base/durable.cpp
  src/document/kernel/kernel.cpp
  src/document/kernel/kernel_history.cpp
  src/worker/methods/edit.cpp
  src/worker/service.cpp
)
target_compile_definitions(editor_fault_points PRIVATE EDITOR_FAULT_POINTS=1)
target_link_libraries(editor_fault_points PRIVATE editor_service)
target_sources(editor_tests PRIVATE $<TARGET_OBJECTS:editor_fault_points>)
target_compile_definitions(editor_tests PRIVATE EDITOR_FAULT_POINTS=1)
add_test(NAME unit COMMAND editor_tests)

if(EDITOR_FUZZ)
  add_executable(editor-fuzz tests/fuzz/fuzz_main.cpp tests/fuzz/fuzz_targets.cpp)
  target_link_libraries(editor-fuzz PRIVATE editor_service)
endif()

add_executable(editor_e2e tests/service/e2e_worker.cpp)
target_link_libraries(editor_e2e PRIVATE editor_document)
target_include_directories(editor_e2e PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/support)
add_test(NAME e2e_worker COMMAND editor_e2e $<TARGET_FILE:editor-worker>)
