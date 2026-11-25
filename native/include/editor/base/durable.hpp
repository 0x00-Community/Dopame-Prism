#pragma once

#include <cstdint>
#include <string>

namespace editor {

enum class Durability : std::uint8_t { Os, Device };

bool sync_file(int fd, Durability level = Durability::Os);
bool sync_directory(const std::string &dir, Durability level = Durability::Os);
bool sync_parent(const std::string &path, Durability level = Durability::Os);

}
