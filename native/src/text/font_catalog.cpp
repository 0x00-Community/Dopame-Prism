#include "text_internal.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace editor {

namespace text {

int css_weight(double coretext_weight) {
  static const double kTrait[] = {-0.8, -0.6, -0.4, 0.0, 0.23, 0.3, 0.4, 0.56, 0.62};
  int best = 0;
  for (int i = 1; i < 9; ++i) {
    if (std::fabs(coretext_weight - kTrait[i]) < std::fabs(coretext_weight - kTrait[best])) {
      best = i;
    }
  }
  return (best + 1) * 100;
}

int stretch_of_width_class(int width_class) {
  static const int kStretch[] = {50, 62, 75, 87, 100, 112, 125, 150, 200};
  return width_class >= 1 && width_class <= 9 ? kStretch[width_class - 1] : 100;
}

FontCatalog group_fonts(std::vector<ListedFace> faces) {
  std::map<std::string, std::size_t> slot;
  std::set<std::pair<std::size_t, std::string>> seen;
  FontCatalog out;
  for (ListedFace &f : faces) {
    if (f.family.empty() || f.family[0] == '.' || f.info.style.empty()) {
      continue;
    }
    const std::string key = lower(f.family);
    auto at = slot.find(key);
    if (at == slot.end()) {
      at = slot.emplace(key, out.families.size()).first;
      out.families.push_back(FontFamilyInfo{f.family, {}});
    }
    const std::string id = f.info.postscript.empty() ? "|" + lower(f.info.style) : f.info.postscript;
    if (!seen.insert({at->second, id}).second) {
      continue;
    }
    out.families[at->second].styles.push_back(std::move(f.info));
  }
  for (FontFamilyInfo &fam : out.families) {
    std::stable_sort(fam.styles.begin(), fam.styles.end(), [](const FontStyleInfo &a, const FontStyleInfo &b) {
      if (a.stretch != b.stretch) {
        return std::abs(a.stretch - 100) < std::abs(b.stretch - 100) ||
               (std::abs(a.stretch - 100) == std::abs(b.stretch - 100) && a.stretch < b.stretch);
      }
      if (a.weight != b.weight) {
        return a.weight < b.weight;
      }
      if (a.italic != b.italic) {
        return !a.italic;
      }
      return lower(a.style) < lower(b.style);
    });
    out.faces += fam.styles.size();
  }
  std::stable_sort(out.families.begin(), out.families.end(),
                   [](const FontFamilyInfo &a, const FontFamilyInfo &b) { return lower(a.family) < lower(b.family); });
  return out;
}

}

}
