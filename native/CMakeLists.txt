cmake_minimum_required(VERSION 3.20)
project(dopame_editor_worker VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")

find_package(Threads REQUIRED)
find_package(ZLIB)

add_compile_options(-Wall -Wextra -Werror -ffp-contract=off)

add_library(editor_core STATIC
  src/assets/status.cpp
  src/assets/tile_store.cpp
  src/assets/sha256.cpp
  src/assets/png_codec.cpp
  src/assets/psd_read.cpp
  src/assets/psd_rle.cpp
  src/assets/psd_text.cpp
  src/assets/psd_write.cpp
  src/assets/image_codec.cpp
  src/assets/mapped_file.cpp
  src/assets/asset_store.cpp
  src/assets/memory.cpp
  src/assets/journal.cpp
  src/scheduler/thread_pool.cpp
  src/operators/adjust.cpp
  src/operators/adjust_auto.cpp
  src/operators/blend.cpp
  src/operators/brush.cpp
  src/operators/brush_heal.cpp
  src/operators/brush_smudge.cpp
  src/operators/effects.cpp
  src/operators/erase.cpp
  src/operators/fill_layer.cpp
  src/operators/filter.cpp
  src/operators/filter_blur.cpp
  src/operators/filter_distort.cpp
  src/operators/filter_other.cpp
  src/operators/filter_render.cpp
  src/operators/filter_stylize.cpp
  src/operators/flood.cpp
  src/operators/gradient.cpp
  src/operators/layer_mask.cpp
  src/operators/mask_lut.cpp
  src/operators/mask_transform.cpp
  src/operators/move_pixels.cpp
  src/operators/composite.cpp
  src/operators/raster_ops.cpp
  src/operators/resize.cpp
  src/operators/selection.cpp
  src/operators/selection_shape.cpp
  src/operators/selection_feather.cpp
  src/operators/mask.cpp
  src/operators/selection_modify.cpp
  src/operators/shape.cpp
  src/operators/rotate.cpp
  src/operators/transform.cpp
  src/document/adjust_args.cpp
  src/document/args.cpp
  src/document/asset_args.cpp
  src/document/shape_args.cpp
  src/document/fill_layer_args.cpp
  src/document/filter_args.cpp
  src/document/path.cpp
  src/document/style_args.cpp
  src/document/document.cpp
  src/document/layer_tree.cpp
  src/document/transaction.cpp
  src/document/psd_document.cpp
  src/document/recovery.cpp
  src/document/ops/op_context.cpp
  src/document/ops/registry.cpp
  src/document/ops/layer_ops.cpp
  src/document/ops/layer_merge_ops.cpp
  src/document/ops/layer_tree_ops.cpp
  src/document/ops/paint_ops.cpp
  src/document/ops/geometry_ops.cpp
  src/document/ops/selection_ops.cpp
  src/document/ops/shape_ops.cpp
  src/document/ops/channel_ops.cpp
  src/document/ops/path_ops.cpp
  src/document/ops/mask_ops.cpp
  src/document/ops/text_ops.cpp
  src/document/kernel.cpp
  src/document/kernel_export.cpp
  src/document/kernel_history.cpp
  src/document/kernel_persist.cpp
  src/document/kernel_read.cpp
  src/host/frame.cpp
)
target_include_directories(editor_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(editor_core SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_definitions(editor_core PUBLIC EDITOR_WORKER_VERSION="${PROJECT_VERSION}")
target_link_libraries(editor_core PUBLIC Threads::Threads)
if(ZLIB_FOUND)
  target_link_libraries(editor_core PUBLIC ZLIB::ZLIB)
  target_compile_definitions(editor_core PRIVATE EDITOR_HAVE_ZLIB=1)
  message(STATUS "editor_core: parallel PNG encoder with zlib ${ZLIB_VERSION_STRING}")
else()
  message(STATUS "editor_core: zlib not found, PNG export falls back to stb_image_write")
endif()

add_library(editor_service STATIC src/worker/service.cpp)
target_link_libraries(editor_service PUBLIC editor_core)

add_executable(editor-worker src/worker/main.cpp)
target_link_libraries(editor-worker PRIVATE editor_service)

add_executable(editor-bench bench/bench.cpp)
target_link_libraries(editor-bench PRIVATE editor_service)

enable_testing()

add_executable(editor_tests
  tests/test_main.cpp
  tests/test_sha256.cpp
  tests/test_tiles.cpp
  tests/test_brush.cpp
  tests/test_blend.cpp
  tests/test_ops.cpp
  tests/test_fill.cpp
  tests/test_resize.cpp
  tests/test_transform.cpp
  tests/test_service.cpp
  tests/test_selection.cpp
  tests/test_selection_service.cpp
  tests/test_adjust.cpp
  tests/test_mask.cpp
  tests/test_mask_service.cpp
  tests/test_text.cpp
  tests/test_png.cpp
  tests/test_assets.cpp
  tests/test_filter.cpp
  tests/test_psd.cpp
  tests/test_recovery.cpp
  tests/test_adjust_layers.cpp
  tests/test_styles.cpp
  tests/test_shapes.cpp
  tests/test_locks.cpp
  tests/test_channels.cpp
  tests/test_adjust_more.cpp
  tests/test_paths.cpp
  tests/test_select_modify.cpp
  tests/test_transform_selection.cpp
  tests/test_fill_layers.cpp
  tests/test_groups.cpp
)
target_link_libraries(editor_tests PRIVATE editor_service)
add_test(NAME unit COMMAND editor_tests)

add_executable(editor_e2e tests/e2e_worker.cpp)
target_link_libraries(editor_e2e PRIVATE editor_core)
add_test(NAME e2e_worker COMMAND editor_e2e $<TARGET_FILE:editor-worker>)
