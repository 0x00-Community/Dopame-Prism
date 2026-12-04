#pragma once

#include "editor/text/text_spec.hpp"

namespace editor {

double text_path_length(const TextSubpath &sp);
double text_path_arc_at(const TextSubpath &sp, double position);
double text_path_position_at(const TextSubpath &sp, double arc);

}
