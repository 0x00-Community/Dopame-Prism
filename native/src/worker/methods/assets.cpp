#include "editor/worker/methods.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/args/asset_args.hpp"

namespace editor {
namespace methods {

Reply asset_begin(Kernel &k, const Json &p, const InFrame &) { return Reply{editor::asset_begin(k.assets(), p), {}}; }

Reply asset_chunk(Kernel &k, const Json &p, const InFrame &in) {
  return Reply{editor::asset_chunk(k.assets(), p, in.binary.data(), in.binary.size()), {}};
}

Reply asset_commit(Kernel &k, const Json &p, const InFrame &) { return Reply{editor::asset_commit(k.assets(), p), {}}; }

Reply asset_read(Kernel &k, const Json &p, const InFrame &) {
  Json result;
  Blob blob = editor::asset_read(k.assets(), p, result);
  return Reply{std::move(result), std::move(blob)};
}

Reply asset_release(Kernel &k, const Json &p, const InFrame &) {
  k.assets().release(get_string(p, "asset_id"));
  return Reply{Json::object(), {}};
}

Reply asset_profile(Kernel &k, const Json &p, const InFrame &) {
  const AssetProfile profile = k.asset_profile(get_string(p, "asset_id"));
  Json out{{"embedded", profile.embedded}};
  if (!profile.embedded) {
    return {std::move(out), {}};
  }
  out["supported"] = profile.supported;
  if (!profile.supported) {
    out["reason"] = profile.reason;
    return {std::move(out), {}};
  }
  out["name"] = profile.name;
  out["hash"] = profile.hash;
  out["srgb"] = profile.srgb;
  return {std::move(out), {}};
}

}
}
