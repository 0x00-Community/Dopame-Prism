#pragma once

#include <cstdint>

namespace editor {
namespace fault {

enum class Action : std::uint8_t { None, Fail };

#if defined(EDITOR_FAULT_POINTS)
Action hit(const char *point);
void barrier(int fd);
#endif

}
}

#if defined(EDITOR_FAULT_POINTS)
#define EDITOR_FAULT(point) ::editor::fault::hit(point)
#define EDITOR_FAULT_SPLIT(size) ((size) / 2)
#define EDITOR_FAULT_BARRIER(fd) ::editor::fault::barrier(fd)
#else
#define EDITOR_FAULT(point) ::editor::fault::Action::None
#define EDITOR_FAULT_SPLIT(size) (size)
#define EDITOR_FAULT_BARRIER(fd) ((void)(fd))
#endif
