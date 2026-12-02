#pragma once

#include "editor/base/json_types.hpp"
#include "editor/document/kernel.hpp"
#include "editor/host/frame.hpp"

#include <functional>

namespace editor {

class Interrupt;

struct JobWork {
  std::function<void(Interrupt *)> run;
  std::function<Reply()> finish;
};

namespace methods {

Reply document_create(Kernel &kernel, const Json &payload, const InFrame &in);
Reply document_duplicate(Kernel &kernel, const Json &payload, const InFrame &in);
Reply document_snapshot(Kernel &kernel, const Json &payload, const InFrame &in);
Reply document_close(Kernel &kernel, const Json &payload, const InFrame &in);
JobWork document_open_png(Kernel &kernel, const Json &payload, const InFrame &in);
JobWork document_open(Kernel &kernel, const Json &payload, const InFrame &in);

Reply asset_begin(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_chunk(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_commit(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_read(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_release(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_profile(Kernel &kernel, const Json &payload, const InFrame &in);

}

}
