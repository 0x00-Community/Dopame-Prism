#pragma once
// ARCH-EDIT-001, Contract v1.0 (DESIGN CONTRACT, not an image-processing implementation)
// C++17 only. Public JSON / IPC representation MUST use versioned schemas.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace editor::contract {

using Revision = std::uint64_t;
using ObjectId = std::string; // UUID or stable opaque token; never a UI ref such as "w3.12"
using DocumentId = std::string;
using TxId = std::string;
using JobId = std::string;

struct RectI final { std::int32_t x=0, y=0, width=0, height=0; };
enum class PixelFormat : std::uint8_t { Rgba8Unorm, Rgba16Float, Rgba32Float, Mask16Unorm, Mask8Unorm };
enum class ColorSpace : std::uint8_t { Srgb, LinearSrgb, DisplayP3, WorkingIcc };
enum class Intent : std::uint8_t { Human, Agent, Automation, Plugin };

struct TileRef final {
    ObjectId asset_id;
    std::uint32_t level=0, x=0, y=0;
    std::uint32_t width=0, height=0;
    PixelFormat format=PixelFormat::Rgba16Float;
    std::string digest_sha256;
};

struct LayerMaskSummary final {
    bool enabled=true;
    std::uint8_t default_value=255;
    std::uint64_t generation=0;
};
struct LayerSummary final {
    ObjectId id;
    std::string name;
    bool visible=true;
    float opacity=1.0f;
    std::optional<LayerMaskSummary> mask;
};
struct SelectionSummary final {
    RectI bounds;
    std::uint64_t generation=0;
};
struct Snapshot final {
    DocumentId document;
    Revision revision=0;
    std::vector<LayerSummary> layers;
    std::optional<SelectionSummary> selection;
};

struct CreateRasterLayer final { ObjectId id; ObjectId parent_id; std::string name; };
struct SetOpacity final { ObjectId layer_id; float opacity; };
struct SetVisibility final { ObjectId layer_id; bool visible; };
struct ApplyMaskStroke final { ObjectId mask_id; ObjectId stroke_asset_id; RectI roi; };
struct AddEffectNode final { ObjectId layer_id; ObjectId effect_id; std::string kind; };
struct AttachGeneratedAsset final { ObjectId target_layer_id; ObjectId asset_id; ObjectId mask_id; };
using EditOp = std::variant<CreateRasterLayer, SetOpacity, SetVisibility,
                            ApplyMaskStroke, AddEffectNode, AttachGeneratedAsset>;

struct PolicyContext final {
    Intent origin=Intent::Human;
    std::string principal;
    std::vector<std::string> granted_scopes;
    bool user_approved=false;
    std::uint64_t gpu_budget_mib=256;
};
struct EditTransaction final {
    TxId id;
    DocumentId document;
    Revision expected_revision=0;
    std::vector<EditOp> operations;
    PolicyContext policy;
};

enum class StatusCode : std::uint8_t {
    Ok, InvalidArgument, NotFound, RevisionConflict, PermissionDenied, OutOfBudget,
    Unsupported, Interrupted, DeadlineExceeded, InternalError, Cancelled
};
struct Status final { StatusCode code=StatusCode::Ok; std::string message; };
struct Validation final { Status status; std::vector<std::string> warnings; };
struct PreviewHandle final { JobId job; Revision source_revision=0; std::vector<TileRef> tiles; };
struct CommitReceipt final { Status status; Revision new_revision=0; TxId id; };

class IEditorKernel {
public:
    virtual ~IEditorKernel() = default;
    virtual Snapshot snapshot(const DocumentId& id) const = 0;
    virtual Validation validate(const EditTransaction& tx) const = 0;
    virtual std::variant<PreviewHandle, Status> preview(const EditTransaction& tx) = 0;
    virtual CommitReceipt commit(const EditTransaction& tx) = 0;
    virtual CommitReceipt undo(const DocumentId& id, Revision expected_revision,
                               const PolicyContext& ctx) = 0;
    virtual bool cancel(const JobId& job) = 0;
};

// ABI note: do NOT export std::string/vector/variant through unstable plugin C ABI.
// For plugins/sidecar use the versioned RPC schemas or an explicitly versioned extern "C" ABI.
} // namespace editor::contract
