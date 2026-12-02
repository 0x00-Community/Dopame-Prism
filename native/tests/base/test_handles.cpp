#include "harness.hpp"

#include "editor/base/c_handle.hpp"
#include "editor/base/cf_ref.hpp"
#include "editor/base/scope_guard.hpp"

#include <stdexcept>
#include <utility>

using namespace editor;

namespace {

struct Thing {
  int id = 0;
};

int destroyed = 0;
int last_destroyed = 0;

void destroy_thing(Thing *t) {
  ++destroyed;
  last_destroyed = t->id;
  delete t;
}

using ThingHandle = CHandle<Thing, &destroy_thing>;

Thing *make_thing(int id) {
  Thing *t = new Thing;
  t->id = id;
  return t;
}

}

TEST(c_handle_never_destroys_a_null_handle) {
  destroyed = 0;
  {
    ThingHandle empty;
    ThingHandle null_one(nullptr);
    CHECK(!empty);
    CHECK(!null_one);
    empty.reset();
    null_one.reset(nullptr);
    FnDeleter<&destroy_thing>()(static_cast<Thing *>(nullptr));
  }
  CHECK_EQ(destroyed, 0);
}

TEST(c_handle_destroys_once_and_moves_ownership) {
  destroyed = 0;
  {
    ThingHandle a(make_thing(1));
    CHECK(a);
    ThingHandle b(std::move(a));
    CHECK(!a);
    CHECK_EQ(b->id, 1);
    ThingHandle c;
    c = std::move(b);
    CHECK(!b);
    CHECK_EQ(destroyed, 0);
  }
  CHECK_EQ(destroyed, 1);
  CHECK_EQ(last_destroyed, 1);
  ThingHandle d(make_thing(2));
  d.reset(make_thing(3));
  CHECK_EQ(destroyed, 2);
  CHECK_EQ(last_destroyed, 2);
  Thing *kept = d.release();
  d.reset();
  CHECK_EQ(destroyed, 2);
  destroy_thing(kept);
  CHECK_EQ(destroyed, 3);
}

TEST(c_handle_releases_its_handle_when_an_exception_leaves_the_scope) {
  destroyed = 0;
  bool caught = false;
  try {
    const ThingHandle owned(make_thing(4));
    throw std::runtime_error("boom");
  } catch (const std::runtime_error &) {
    caught = true;
  }
  CHECK(caught);
  CHECK_EQ(destroyed, 1);
  CHECK_EQ(last_destroyed, 4);
}

TEST(c_handle_owns_directories_and_files) {
  const UniqueDir missing(::opendir("/nonexistent-editor-dir"));
  CHECK(!missing);
  const UniqueDir root(::opendir("/"));
  CHECK(root);
  const UniqueFile none(::fopen("/nonexistent-editor-dir/file", "r"));
  CHECK(!none);
}

TEST(depth_guard_restores_the_counter_on_return_and_on_throw) {
  int depth = 0;
  {
    const DepthGuard outer(depth);
    CHECK_EQ(depth, 1);
    {
      const DepthGuard inner(depth);
      CHECK_EQ(depth, 2);
    }
    CHECK_EQ(depth, 1);
  }
  CHECK_EQ(depth, 0);
  try {
    const DepthGuard guard(depth);
    throw std::runtime_error("nested");
  } catch (const std::runtime_error &) {
  }
  CHECK_EQ(depth, 0);
}

#if defined(__APPLE__)

TEST(cf_ref_is_null_safe_and_balances_retain_and_release) {
  {
    const CFRef<CFStringRef> empty;
    const CFRef<CFStringRef> adopted_null = cf_adopt<CFStringRef>(nullptr);
    const CFRef<CFStringRef> retained_null = cf_retain<CFStringRef>(nullptr);
    CHECK(!empty && !adopted_null && !retained_null);
  }
  CFMutableArrayRef raw = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
  REQUIRE(raw != nullptr);
  CFRetain(raw);
  const CFIndex base = CFGetRetainCount(raw);
  {
    CFRef<CFMutableArrayRef> owner = cf_adopt(raw);
    {
      const CFRef<CFMutableArrayRef> extra = cf_retain(raw);
      CHECK_EQ(CFGetRetainCount(raw), base + 1);
    }
    CHECK_EQ(CFGetRetainCount(raw), base);
    CFRef<CFMutableArrayRef> moved(std::move(owner));
    CHECK(!owner);
    CHECK(moved.get() == raw);
    CHECK_EQ(CFGetRetainCount(raw), base);
  }
  CHECK_EQ(CFGetRetainCount(raw), base - 1);
  CFRelease(raw);
}

#endif
