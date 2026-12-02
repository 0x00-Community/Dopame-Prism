#include "harness.hpp"

#include "editor/base/scratch.hpp"

#include <cstddef>
#include <thread>
#include <vector>

using namespace editor;

TEST(scratch_buffer_keeps_its_items_between_leases_until_trimmed) {
  ScratchBuffer<float> buffer;
  {
    ScratchLease<float> lease(buffer, 1000);
    CHECK_EQ(lease.size(), std::size_t{1000});
    lease[3] = 7.0f;
  }
  {
    ScratchLease<float> lease(buffer);
    CHECK_EQ(lease.size(), std::size_t{1000});
    CHECK_EQ(lease[3], 7.0f);
  }
  CHECK(trim_scratch(std::size_t{1} << 30) == 0);
  CHECK(trim_scratch(0) >= 1000 * sizeof(float));
  ScratchLease<float> lease(buffer, 4);
  CHECK_EQ(lease.size(), std::size_t{4});
  CHECK_EQ(lease[0], 0.0f);
}

TEST(scratch_buffer_is_not_trimmed_while_leased_and_nests_on_its_thread) {
  ScratchBuffer<int> buffer;
  ScratchLease<int> outer(buffer, 64);
  outer[0] = 5;
  {
    ScratchLease<int> inner(buffer);
    CHECK_EQ(inner[0], 5);
    inner[1] = 6;
  }
  std::thread other([] { trim_scratch(0); });
  other.join();
  CHECK_EQ(outer.size(), std::size_t{64});
  CHECK_EQ(outer[1], 6);
  std::vector<std::vector<float>> nested(3, std::vector<float>(100));
  CHECK_EQ(held_bytes(nested), 3 * sizeof(std::vector<float>) + 3 * 100 * sizeof(float));
}

TEST(scratch_buffers_of_exited_threads_leave_the_registry) {
  trim_scratch(0);
  std::thread worker([] {
    thread_local ScratchBuffer<double> buffer;
    ScratchLease<double> lease(buffer, 4096);
  });
  worker.join();
  CHECK_EQ(trim_scratch(0), std::size_t{0});
}
