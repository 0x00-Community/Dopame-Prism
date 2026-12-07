#pragma once

#include "editor/base/blob.hpp"
#include "editor/base/json_types.hpp"
#include "editor/document/kernel/kernel.hpp"
#include "editor/host/frame.hpp"

#include <functional>

namespace editor {

class Interrupt;

struct Reply {
  Json result;
  Blob binary;
};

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
JobWork document_export(Kernel &kernel, const Json &payload, const InFrame &in);
JobWork document_export_png(Kernel &kernel, const Json &payload, const InFrame &in);
Reply proof_profiles(Kernel &kernel, const Json &payload, const InFrame &in);
Reply proof_lut(Kernel &kernel, const Json &payload, const InFrame &in);
Reply text_layout(Kernel &kernel, const Json &payload, const InFrame &in);
Reply text_fonts(Kernel &kernel, const Json &payload, const InFrame &in);
Reply document_recover(Kernel &kernel, const Json &payload, const InFrame &in);
Reply journal_list(Kernel &kernel, const Json &payload, const InFrame &in);
Reply journal_discard(Kernel &kernel, const Json &payload, const InFrame &in);
Reply journal_cleanup(Kernel &kernel, const Json &payload, const InFrame &in);
Reply edit_validate(Kernel &kernel, const Json &payload, const InFrame &in);
JobWork edit_commit(Kernel &kernel, const Json &payload, const InFrame &in);
Reply edit_undo(Kernel &kernel, const Json &payload, const InFrame &in);
Reply edit_redo(Kernel &kernel, const Json &payload, const InFrame &in);
Reply edit_preview_drop(Kernel &kernel, const Json &payload, const InFrame &in);
Reply edit_preview_keep(Kernel &kernel, const Json &payload, const InFrame &in);
Reply history_list(Kernel &kernel, const Json &payload, const InFrame &in);
Reply history_snapshot(Kernel &kernel, const Json &payload, const InFrame &in);
Reply history_configure(Kernel &kernel, const Json &payload, const InFrame &in);
Reply history_purge(Kernel &kernel, const Json &payload, const InFrame &in);

Reply asset_begin(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_chunk(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_commit(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_read(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_release(Kernel &kernel, const Json &payload, const InFrame &in);
Reply asset_profile(Kernel &kernel, const Json &payload, const InFrame &in);

Reply layer_read(Kernel &kernel, const Json &payload, const InFrame &in);
Reply composite_read(Kernel &kernel, const Json &payload, const InFrame &in);
Reply edges_read(Kernel &kernel, const Json &payload, const InFrame &in);
Reply composite_histogram(Kernel &kernel, const Json &payload, const InFrame &in);
Reply find_photos(Kernel &kernel, const Json &payload, const InFrame &in);
Reply layer_thumbnail(Kernel &kernel, const Json &payload, const InFrame &in);
Reply selection_read(Kernel &kernel, const Json &payload, const InFrame &in);
Reply mask_read(Kernel &kernel, const Json &payload, const InFrame &in);
Reply channel_read(Kernel &kernel, const Json &payload, const InFrame &in);
Reply path_trace(Kernel &kernel, const Json &payload, const InFrame &in);

}

}
