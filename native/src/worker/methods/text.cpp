#include "editor/worker/methods.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/text/text_layout.hpp"

namespace editor {
namespace methods {

Reply text_layout(Kernel &k, const Json &payload, const InFrame &) {
  TextEngine &typeset = k.typeset();
  Json probe{{"text", payload.contains("text") ? payload["text"] : Json()}};
  const TextSpec text = parse_text_spec(probe);
  const double scale = has_field(payload, "scale") ? get_number_in(payload, "scale", 0.05, 16.0) : 1.0;
  const bool raster = has_field(payload, "raster") && get_bool(payload, "raster");
  TextLayout layout = typeset.layout(text, scale);
  if (!raster) {
    return Reply{text_layout_json(layout, nullptr), {}};
  }
  TextRect clip;
  const bool clipped = has_field(payload, "clip");
  if (clipped) {
    const Json &c = require_object(payload, "clip");
    const std::int64_t lim = std::int64_t{1} << 30;
    clip = {get_int_in(c, "x", -lim, lim), get_int_in(c, "y", -lim, lim), get_int_in(c, "w", 0, lim),
            get_int_in(c, "h", 0, lim)};
  }
  TextRaster r = typeset.rasterize(text, layout, clipped ? &clip : nullptr);
  Json result = text_layout_json(layout, &r);
  return Reply{std::move(result), blob_from(std::move(r.rgba))};
}

}
}
