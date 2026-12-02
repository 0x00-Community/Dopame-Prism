#pragma once

#if defined(__APPLE__)

#include <CoreFoundation/CoreFoundation.h>

#include <memory>
#include <type_traits>

namespace editor {

struct CFReleaser {
  void operator()(CFTypeRef p) const noexcept {
    if (p) {
      CFRelease(p);
    }
  }
};

template <class Ref> using CFRef = std::unique_ptr<std::remove_pointer_t<Ref>, CFReleaser>;

template <class Ref> CFRef<Ref> cf_adopt(Ref ref) noexcept { return CFRef<Ref>(ref); }

template <class Ref> CFRef<Ref> cf_retain(Ref ref) noexcept {
  if (ref) {
    CFRetain(ref);
  }
  return CFRef<Ref>(ref);
}

}

#endif
