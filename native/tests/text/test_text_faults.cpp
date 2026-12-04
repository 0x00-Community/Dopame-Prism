#include "alloc_fault.hpp"
#include "harness.hpp"

#include "../../src/text/text_internal.hpp"

#include <string>

using namespace editor;

namespace {

std::string fonts() {
  const std::string here = __FILE__;
  return here.substr(0, here.rfind("/text/")) + "/fixtures/fonts";
}

}

TEST(fault_face_registry_survives_allocation_failures_while_opening_faces) {
  const std::string dir = fonts();
  test_support::sweep_faults("face registry", 0, [&] {
    text::FaceRegistry reg;
    reg.set_dir(dir);
    const std::size_t latin = reg.primary("Noto Sans", "", false, true);
    bool found = false;
    const std::size_t cjk = reg.for_codepoint(latin, U'中', "Noto Sans", found);
    FontName font;
    const bool named = reg.postscript(reg.postscript_name({"Noto Sans", false, false, {}}), font);
    const std::string &family = font.family;
    const bool bold = font.bold;
    const text::Face &face = reg.face(latin);
    return face.file.path + "|" + std::to_string(face.file.synthetic_italic) + "|" + reg.face(cjk).file.path + "|" +
           std::to_string(found) + "|" + std::to_string(named) + family + std::to_string(bold) +
           std::to_string(face.ft != nullptr) + std::to_string(face.font != nullptr);
  });
}
