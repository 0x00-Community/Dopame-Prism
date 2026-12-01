#include "EditorKernelContracts.hpp"
#include <cassert>
#include <type_traits>
using namespace editor::contract;
int main() {
  static_assert(__cplusplus >= 201703L, "requires C++17");
  static_assert(std::is_abstract<IEditorKernel>::value, "kernel is an interface");
  EditTransaction tx{};
  tx.id="tx-001"; tx.document="document-001"; tx.expected_revision=11;
  tx.operations.push_back(SetOpacity{"layer-a", 0.5f});
  tx.policy.origin=Intent::Agent;
  const auto *p=std::get_if<SetOpacity>(&tx.operations[0]);
  assert(p && p->opacity == 0.5f && tx.expected_revision == 11);
  assert(!tx.policy.user_approved);
  return 0;
}
