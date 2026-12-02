#pragma once

#include <string>
#include <vector>

namespace editor {

namespace text {

bool is_space(char32_t c);
bool is_ideographic(char32_t c);
std::vector<bool> break_opportunities(const std::u32string &text);

enum class VerticalOrientation { Rotated, Upright, UprightUnlessVert, RotatedUnlessVert };

VerticalOrientation vertical_orientation(char32_t c);
char32_t vertical_presentation_form(char32_t c);

}

}
