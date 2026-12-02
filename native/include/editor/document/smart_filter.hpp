#pragma once

#include "editor/base/json_types.hpp"
#include "editor/model/smart_object.hpp"

#include <memory>
#include <utility>

namespace editor {

struct SmartFilterArgs {
  Json json;
};

inline SmartFilter make_smart_filter(Parsed<FilterParams> params, Json args, bool enabled) {
  return SmartFilter{std::move(params), std::make_shared<const SmartFilterArgs>(SmartFilterArgs{std::move(args)}), enabled};
}

}
