#include "harness.hpp"

#include "editor/base/blob.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>

using namespace editor;

TEST(tile_bounds_and_sparse_release) {
  Raster r(300, 260);
  CHECK_EQ(r.tiles_x(), 2);
  CHECK_EQ(r.tiles_y(), 2);
  CHECK(r.bounds().empty());
  Tile &t = r.writable(1, 1);
  std::uint8_t *p = t.px + static_cast<std::size_t>(3) * kTileStride + 5 * 4;
  p[3] = 7;
  r.finish(1, 1);
  CHECK(r.tile(1, 1) != nullptr);
  CHECK(r.bounds() == (IRect{256 + 5, 256 + 3, 1, 1}));
  Tile &t2 = r.writable(1, 1);
  std::memset(t2.px, 0, kTileBytes);
  r.finish(1, 1);
  CHECK(r.tile(1, 1) == nullptr);
  Tile &t3 = r.writable(0, 0);
  t3.px[0] = 9;
  r.finish(0, 0);
  CHECK(r.tile(0, 0) != nullptr);
  CHECK(r.bounds().empty());
}

TEST(tile_copy_on_write_keeps_snapshot) {
  Raster a(256, 256);
  a.writable(0, 0).px[3] = 200;
  a.finish(0, 0);
  Raster snapshot = a;
  CHECK(snapshot.shares_tile(a, 0, 0));
  a.writable(0, 0).px[3] = 100;
  a.finish(0, 0);
  CHECK(!snapshot.shares_tile(a, 0, 0));
  CHECK_EQ(snapshot.tile(0, 0)->px[3], 200);
  CHECK_EQ(a.tile(0, 0)->px[3], 100);
  Tile *before = &a.writable(0, 0);
  CHECK(before == &a.writable(0, 0));
}

TEST(thread_pool_runs_every_item_once) {
  ThreadPool pool(4);
  for (int round = 0; round < 50; ++round) {
    std::vector<std::atomic<int>> hits(1000);
    pool.parallel_for(hits.size(), [&](std::size_t i) { hits[i].fetch_add(1); });
    bool all_once = true;
    for (auto &h : hits) {
      all_once = all_once && h.load() == 1;
    }
    CHECK(all_once);
  }
  std::atomic<int> nested{0};
  pool.parallel_for(8, [&](std::size_t) { pool.parallel_for(8, [&](std::size_t) { nested.fetch_add(1); }); });
  CHECK_EQ(nested.load(), 64);
  bool thrown = false;
  try {
    pool.parallel_for(100, [&](std::size_t i) {
      if (i == 42) {
        throw std::runtime_error("boom");
      }
    });
  } catch (const std::runtime_error &) {
    thrown = true;
  }
  CHECK(thrown);
  std::atomic<int> after{0};
  pool.parallel_for(10, [&](std::size_t) { after.fetch_add(1); });
  CHECK_EQ(after.load(), 10);
}

TEST(heap_malloc_refuses_sizes_that_overflow_its_header) {
  CHECK(heap_malloc(SIZE_MAX) == nullptr);
  CHECK(heap_malloc(SIZE_MAX - 8) == nullptr);
  void *small = heap_malloc(32);
  REQUIRE(small != nullptr);
  CHECK(heap_realloc(small, SIZE_MAX) == nullptr);
  heap_free(small);
}

TEST(released_tiles_return_their_blocks_to_the_cache) {
  {
    TilePtr a = make_zero_tile();
    TilePtr b = clone_tile(*a);
    CHECK(a->px != b->px);
  }
  CHECK(cached_blocks() >= 2);
  Blob small = make_blob(100);
  Blob large = make_blob(kPageBlockMin * 2);
  REQUIRE(small.bytes() != nullptr);
  REQUIRE(large.bytes() != nullptr);
  small.bytes()[99] = 1;
  large.bytes()[kPageBlockMin * 2 - 1] = 1;
}
