#pragma once

#include <dirent.h>
#include <stdio.h>

#include <memory>

namespace editor {

template <auto Destroy> struct FnDeleter {
  template <class T> void operator()(T *p) const noexcept {
    if (p) {
      Destroy(p);
    }
  }
};

template <class T, auto Destroy> using CHandle = std::unique_ptr<T, FnDeleter<Destroy>>;

using UniqueDir = CHandle<DIR, &::closedir>;
using UniqueFile = CHandle<FILE, &::fclose>;

}
