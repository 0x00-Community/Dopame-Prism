#pragma once

#include "../../assets/psd/psd_descriptor_internal.hpp"

#include "editor/model/smart_object.hpp"

#include <string>
#include <vector>

namespace editor {

struct PsdFilterStack {
  std::vector<SmartFilter> filters;
  bool mask_enabled = true;
  bool mask_linked = false;
  std::vector<std::string> notes;
};

PsdFilterStack filters_from_psd(const Descriptor &style);
Descriptor filters_to_psd(const SmartObject &smart, std::vector<std::string> &notes);

}
