#include "editor/base/scratch.hpp"

#include <mutex>

namespace editor {

namespace {

std::mutex registry_mutex;
ScratchSlot *registry_head = nullptr;

}

ScratchSlot::ScratchSlot() {
  std::lock_guard<std::mutex> lock(registry_mutex);
  next_ = registry_head;
  if (next_) {
    next_->prev_ = this;
  }
  registry_head = this;
}

ScratchSlot::~ScratchSlot() {
  std::lock_guard<std::mutex> lock(registry_mutex);
  if (prev_) {
    prev_->next_ = next_;
  } else {
    registry_head = next_;
  }
  if (next_) {
    next_->prev_ = prev_;
  }
}

std::size_t ScratchSlot::try_trim(std::size_t keep_bytes) noexcept {
  int state = kIdle;
  if (!state_.compare_exchange_strong(state, kClosed, std::memory_order_acquire)) {
    return 0;
  }
  const std::size_t freed = drop_if_larger(keep_bytes);
  open();
  return freed;
}

std::size_t trim_scratch(std::size_t keep_bytes) {
  std::lock_guard<std::mutex> lock(registry_mutex);
  std::size_t freed = 0;
  for (ScratchSlot *slot = registry_head; slot; slot = slot->next_) {
    freed += slot->try_trim(keep_bytes);
  }
  return freed;
}

}
