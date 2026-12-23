/// @file
/// @brief Checks that references do not outlive what they refer to, or reach another thread.

#include "borrow_pass.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/module.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

void BorrowPass::check_escape(const Loans& loans, source::SourceSpan span, std::string_view where) {
  for (const Loan& l : loans) {
    if (!l.is_local())
      continue;
    report(Code::S0041,
           support::format("{} refers to {}, which ends with this function", where, target_name(l)),
           span,
           "return or store an owned value instead, such as "
           "'String(s as str)', a copy, or 'Owned(value)'");
    return;
  }
}

void BorrowPass::check_returned_tasks(const Loans& loans, TypeId type, source::SourceSpan span) {
  RefTypes returned;
  collect_ref_types(type, returned);
  if (returned.tasks.empty())
    return;
  for (const Loan& l : loans) {
    if (l.kind != OriginKind::Outside || l.deep || l.id >= fn_->locals.size())
      continue;
    const HirLocal& param = fn_->locals[l.id];
    const auto levels = levels_of(param.type, {});
    if (levels.size() < 2 || !hands_out_tasks(returned, levels[1].refs))
      continue;
    report(Code::S0041,
           support::format("the returned task may use what '{}' points to, but it "
                           "looks like one of the tasks that are there",
                           param.name),
           span, "give the task its own copy of what it needs, or a sync.Arc");
    return;
  }
}

void BorrowPass::check_kept(const Loan& place, const Loans& value, source::SourceSpan span) {
  for (const Loan& l : value) {
    if (l.kind != OriginKind::Outside || signature_shows(place, l))
      continue;
    const bool is_self = place.id == l.id;
    report(Code::S0041,
           support::format("{} may keep a reference into {} after the "
                           "call, which its caller cannot know",
                           target_name(place), is_self ? "itself" : target_name(l)),
           span,
           "store an owned value, or take a parameter of the type that is "
           "stored");
    return;
  }
}

std::string BorrowPass::single_coroutine_type(TypeId id, std::set<TypeId>& seen) const {
  if (id == kInvalidTypeId || !seen.insert(id).second)
    return {};
  const auto first_of = [&](const std::vector<TypeId>& ids) {
    for (const TypeId t : ids) {
      if (auto n = single_coroutine_type(t, seen); !n.empty())
        return n;
    }
    return std::string{};
  };
  return std::visit(
      [&](const auto& k) -> std::string {
        using T = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<T, StructType>) {
          const auto& hs = mod_.structs[k.struct_id];
          const bool has_raw =
              std::ranges::contains(hs.fields, mod_.types.raw_ptr_ty(), &HirStructField::type);
          if (hs.coroutines == CoroutineUse::One ||
              (has_raw && hs.coroutines == CoroutineUse::ByFields))
            return mod_.types.to_string(id);
          std::vector<TypeId> parts = hs.type_args;
          for (const auto& f : hs.fields)
            parts.push_back(f.type);
          return first_of(parts);
        } else if constexpr (std::is_same_v<T, EnumType>) {
          const auto& he = mod_.enums[k.enum_id];
          std::vector<TypeId> parts = he.type_args;
          for (const auto& v : he.variants)
            parts.insert(parts.end(), v.payload.begin(), v.payload.end());
          return first_of(parts);
        } else if constexpr (std::is_same_v<T, InterfaceType>) {
          return mod_.interfaces[k.iface_id].is_sendable ? std::string{} : mod_.types.to_string(id);
        } else if constexpr (std::is_same_v<T, PointerType>) {
          return single_coroutine_type(k.pointee, seen);
        } else if constexpr (std::is_same_v<T, SliceType> || std::is_same_v<T, ArrayType>) {
          return single_coroutine_type(k.elem, seen);
        } else if constexpr (std::is_same_v<T, TupleType>) {
          return first_of(k.elems);
        } else if constexpr (std::is_same_v<T, UnionType>) {
          return first_of(k.members);
        } else {
          return {};
        }
      },
      mod_.types.get(id).kind);
}

void BorrowPass::check_sendable(const Loans& loans, source::SourceSpan span,
                                std::string_view what) {
  if (loans.empty())
    return;
  report(Code::S0043, support::format("{} cannot hold a reference", what), span,
         "send an owned value; to share one, use sync.Arc![sync.Mutex![T]]");
}

} // namespace slang::sema
