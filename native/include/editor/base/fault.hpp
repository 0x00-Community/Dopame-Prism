#pragma once

#include <cstdint>

namespace editor {
namespace fault {

enum class Action : std::uint8_t { None, Fail };

#if defined(EDITOR_FAULT_POINTS)
Action hit(const char *point);
// A sync that the point makes fail; a test may count it as having reached the disk all the same (an fsync that
// reports EIO may or may not have written the data).
Action hit_sync(const char *point, int fd);
void barrier(int fd);
#endif

}
}

#if defined(EDITOR_FAULT_POINTS)
#define EDITOR_FAULT(point) ::editor::fault::hit(point)
#define EDITOR_FAULT_SYNC(point, fd) ::editor::fault::hit_sync(point, fd)
#define EDITOR_FAULT_SPLIT(size) ((size) / 2)
#define EDITOR_FAULT_BARRIER(fd) ::editor::fault::barrier(fd)
#else
#define EDITOR_FAULT(point) ::editor::fault::Action::None
#define EDITOR_FAULT_SYNC(point, fd) ((void)(fd), ::editor::fault::Action::None)
#define EDITOR_FAULT_SPLIT(size) (size)
#define EDITOR_FAULT_BARRIER(fd) ((void)(fd))
#endif
