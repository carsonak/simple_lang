/// @file
/// @brief Finds which generic functions need the zero value of a type parameter.

#include "zero_needs.hpp"

#include "module_analyzer.hpp"
#include "zero_values.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/diag/codes.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <utility>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// @brief Records every name under which the code of a function knows a type parameter.
/// @param own Type parameters of the function.
/// @param type The type parameter.
/// @param span Place that needs it.
/// @param into Needs of the function.
/// @return Whether one of them is new.
bool add_need(const std::map<std::string, TypeId>& own, TypeId type, source::SourceSpan span,
              std::map<std::string, source::SourceSpan>& into) {
  bool is_new = false;
  for (const auto& [name, id] : own) {
    if (id == type)
      is_new |= into.try_emplace(name, span).second;
  }
  return is_new;
}

/// @brief Returns the place of a span as `ZeroNeeds::mistakes` keeps it.
/// @param span Any span.
/// @return Its file and offset.
std::pair<std::uint32_t, std::size_t> place_of(source::SourceSpan span) {
  return {span.start.file, span.start.offset};
}

} // namespace

ZeroNeedCheck::Scope::Scope(ModuleAnalyzer& analyzer, ZeroUser user,
                            const std::map<std::string, hir::TypeId>& own)
    : a_(analyzer), outer_user_(std::exchange(a_.zero_search_.user, user)),
      outer_own_(std::exchange(a_.zero_search_.own, &own)) {}

ZeroNeedCheck::Scope::~Scope() {
  a_.zero_search_.user = outer_user_;
  a_.zero_search_.own = outer_own_;
}

bool ZeroNeedCheck::is_noting() const {
  return a_.zero_search_.user.has_value();
}

void ZeroNeedCheck::note_value(TypeId type, source::SourceSpan span) {
  const auto& user = a_.zero_search_.user;
  if (!user)
    return;
  std::set<TypeId> open;
  (void)ZeroValues(a_).missing_zero(type, &open);
  for (const TypeId param : open) {
    if (!a_.has_bound(param, Bound::Zero))
      add_need(*a_.zero_search_.own, param, place_to_blame(span), a_.zero_search_.needs[*user]);
  }
}

void ZeroNeedCheck::note_mistake(source::SourceSpan span) {
  if (is_noting())
    a_.zero_needs_.mistakes.insert(place_of(span));
}

void ZeroNeedCheck::note_use(ZeroUser used, const std::map<std::string, TypeId>& args,
                             source::SourceSpan span) {
  const auto& user = a_.zero_search_.user;
  if (!user || args.empty())
    return;
  std::set<TypeId> promised;
  for (const auto& [name, id] : *a_.zero_search_.own) {
    if (a_.has_bound(id, Bound::Zero))
      promised.insert(id);
  }
  a_.zero_search_.uses.push_back(ZeroUse{.user = *user,
                                         .own = *a_.zero_search_.own,
                                         .used = used,
                                         .args = args,
                                         .promised = std::move(promised),
                                         .span = place_to_blame(span)});
}

void ZeroNeedCheck::spread() {
  a_.zero_needs_.params = std::move(a_.zero_search_.needs);
  const auto& uses = a_.zero_search_.uses;
  // Functions may use each other in a circle. Every round adds a need or is the last.
  for (bool has_changed = true; has_changed;) {
    has_changed = false;
    for (const ZeroUse& use : uses) {
      std::set<TypeId> open;
      (void)missing(use.used, use.args, &open);
      for (const TypeId param : open) {
        if (!use.promised.contains(param))
          has_changed |= add_need(use.own, param, use.span, a_.zero_needs_.params[use.user]);
      }
    }
  }
  for (const ZeroUse& use : uses) {
    if (!are_met(use.used, use.args, use.span))
      a_.zero_needs_.mistakes.insert(place_of(use.span));
  }
}

bool ZeroNeedCheck::limits(const ast::FunDecl& method) const {
  // Every value of the type needs these two, so they cannot be missing.
  if (!method.generics.empty() || method.name == "drop" || method.name == "relocate")
    return false;
  const auto needs = a_.zero_needs_.params.find(ZeroUser{.function = &method});
  return needs != a_.zero_needs_.params.end() && !needs->second.empty();
}

std::optional<MissingZero> ZeroNeedCheck::missing(ZeroUser user,
                                                  const std::map<std::string, TypeId>& args,
                                                  std::set<TypeId>* open) const {
  const auto needs = a_.zero_needs_.params.find(user);
  if (needs == a_.zero_needs_.params.end())
    return std::nullopt;
  for (const auto& [name, span] : needs->second) {
    const auto arg = args.find(name);
    if (arg == args.end())
      continue;
    if (std::string why = ZeroValues(a_).missing_zero(arg->second, open); !why.empty())
      return MissingZero{.type = arg->second, .why = std::move(why)};
  }
  return std::nullopt;
}

bool ZeroNeedCheck::are_met(ZeroUser user, const std::map<std::string, TypeId>& args,
                            std::optional<source::SourceSpan> span) {
  const auto lacking = missing(user, args);
  if (!lacking)
    return true;
  if (!span)
    return false;
  const source::SourceSpan blamed = place_to_blame(*span);
  const auto& [name, needed_at] = *a_.zero_needs_.params.at(user).begin();
  const std::string line = needed_at.start.file == blamed.start.file
                               ? support::format(" in line {}", needed_at.start.line)
                               : std::string{};
  a_.report_once(diag::Code::S0020,
                 support::format("type '{}' has no zero value: {}",
                                 a_.mod_.types.to_string(lacking->type), lacking->why),
                 blamed,
                 support::format("'{}' starts with the zero value of its '{}'{}; use a type that "
                                 "has one, such as an Option",
                                 user.function->name, name, line));
  return false;
}

source::SourceSpan ZeroNeedCheck::place_to_blame(source::SourceSpan span) const {
  if (a_.zero_needs_.mistakes.contains(place_of(span)))
    return span;
  return a_.default_used_at_.value_or(a_.requested_at_.value_or(span));
}

} // namespace slang::sema
