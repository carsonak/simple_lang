/// @file
/// @brief What a written name stands for, and who may use it.

#include "name_lookup.hpp"

#include "slang/support/spelling.hpp"

#include "slang/support/format.hpp"
#include "integer_methods.hpp"
#include "syntax_queries.hpp"

#include <string>
#include <string_view>
#include <utility>
#include "slang/diag/codes.hpp"
#include "slang/ast/prelude.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

std::string NameLookup::qualify_name(std::string_view prefix,
                                     std::string_view name) const
{
    if (prefix.empty())
        return std::string(name);
    return support::format("{}.{}", prefix, name);
}

std::string
NameLookup::resolve_local_or_qualified(std::string_view name) const
{
    const auto declared = [this](const std::string& key) {
        return fn_sigs_.contains(key) || struct_decls_.contains(key) ||
               enum_decls_.contains(key) || const_decls_.contains(key) ||
               alias_decls_.contains(key) || interface_decls_.contains(key);
    };
    const std::string own = qualify_name(cur_module_prefix_, name);
    if (declared(own))
        return own;
    if (ast::is_prelude_name(name)) {
        if (std::string core = support::format("std.core.{}", name);
            declared(core))
            return core;
    }
    // Names without a prefix belong to the program, whose modules do not see
    // them. `extern` functions have no module, and built-in names stay.
    std::string bare(name);
    const auto fn = fn_sigs_.find(bare);
    const bool external =
        fn != fn_sigs_.end() && fn->second.ast != nullptr &&
        fn->second.ast->is_extern;
    if (declared(bare) && !external && !is_builtin_type_name(name))
        return own;
    return bare;
}

const std::string* NameLookup::find_import(std::string_view name,
                                           source::SourceSpan span) const
{
    const auto file = import_aliases_.find(span.start.file);
    if (file == import_aliases_.end())
        return nullptr;
    const auto module = file->second.find(std::string(name));
    return module != file->second.end() ? &module->second : nullptr;
}

void NameLookup::report_once(Code code, std::string message,
                             source::SourceSpan span, std::string hint)
{
    if (reported_
            .emplace(span.start.file, span.start.offset, message)
            .second)
        diag_.report(code, std::move(message), span, std::move(hint));
}

bool NameLookup::is_private_item(const std::string& name) const
{
    const auto hidden = [&name](const auto& declarations) {
        const auto found = declarations.find(name);
        return found != declarations.end() && !found->second->is_pub;
    };
    const auto fn = fn_sigs_.find(name);
    return (fn != fn_sigs_.end() && fn->second.ast != nullptr &&
            !fn->second.ast->is_pub) ||
           hidden(struct_decls_) || hidden(enum_decls_) ||
           hidden(interface_decls_) || hidden(alias_decls_) ||
           hidden(const_decls_);
}

std::string NameLookup::imported_item(const std::string& module,
                                      std::string_view name,
                                      source::SourceSpan span)
{
    std::string item = qualify_name(module, name);
    if (module != cur_module_prefix_ && is_private_item(item))
        report_once(Code::S0051,
                    support::format("'{}' is private to the module '{}'", name,
                                    module),
                    span, "only names marked 'pub' can be used here");
    return item;
}

void NameLookup::require_visible_method(const FnSig& method,
                                        source::SourceSpan span)
{
    // The type of a value is known only in an instance of a generic function;
    // what its body may call was settled where it is written.
    if (method.ast == nullptr || method.ast->is_pub ||
        method.owner_struct.empty() ||
        method.module_prefix == cur_module_prefix_ ||
        (cur_fn_ != nullptr && cur_fn_->is_monomorphized))
        return;
    report_once(Code::S0051,
                support::format("method '{}' is private to the module '{}'",
                                method.ast->name, method.module_prefix),
                span, "only methods marked 'pub' can be called here");
}

void NameLookup::require_visible_field(const HirStruct& owner,
                                       const HirStructField& field,
                                       source::SourceSpan span, FieldUse use)
{
    const std::string module = module_prefix_of(owner.name);
    if (field.is_pub || module == cur_module_prefix_ ||
        (cur_fn_ != nullptr && cur_fn_->is_monomorphized))
        return;
    std::string hint;
    for (const std::string& name : owner.methods) {
        const auto& method = fn_sigs_.at(name);
        if (method.ast == nullptr || !method.ast->is_pub)
            continue;
        const std::string_view written = method.ast->name;
        if (use == FieldUse::Literal && written == "new")
            hint = "call the type instead: 'Type(...)'";
        // `len` gives the field `length`, `name` the field `name`.
        if (use == FieldUse::Access && written.size() >= 3 &&
            field.name.starts_with(written))
            hint = support::format("use the method '{}()'", written);
    }
    report_once(Code::S0051,
                support::format("field '{}' is private to the module '{}'",
                                field.name, module),
                span,
                hint.empty() ? "only fields marked 'pub' can be used here"
                             : std::move(hint));
}

namespace {

/// @brief Offers each name of a map whose key starts with @p prefix and has
///        no further `.` after it, without the prefix.
/// @param map Declarations by qualified name.
/// @param prefix Module or type and a trailing `.`.
/// @param out Collects the names.
template <typename Map>
void offer_members(const Map& map, const std::string& prefix,
                   support::Closest& out)
{
    for (auto it = map.lower_bound(prefix);
         it != map.end() && it->first.starts_with(prefix); ++it) {
        const std::string_view rest =
            std::string_view(it->first).substr(prefix.size());
        if (!rest.contains('.'))
            out.offer(rest);
    }
}

} // namespace

std::string NameLookup::near_name(std::string_view name,
                                  source::SourceSpan span) const
{
    support::Closest near(name);
    for (std::size_t s = scopes_.size(); s > 0; --s)
        for (const LocalId id : scopes_[s - 1].declared_locals)
            near.offer(local_states_[id].name);
    const std::string own =
        cur_module_prefix_.empty() ? std::string{} : cur_module_prefix_ + ".";
    offer_members(fn_sigs_, own, near);
    offer_members(const_decls_, own, near);
    offer_members(struct_decls_, own, near);
    offer_members(enum_decls_, own, near);
    offer_members(interface_decls_, own, near);
    offer_members(alias_decls_, own, near);
    if (const auto file = import_aliases_.find(span.start.file);
        file != import_aliases_.end())
        for (const auto& [alias, _] : file->second)
            near.offer(alias);
    for (const std::string_view builtin :
         {"Region", "Task", "Chan", "drop", "guard", "print", "println",
          "eprint", "eprintln", "dbg", "bigrat", "bigfloat", "Option", "Result",
          "Ordering", "FmtBuf", "panic", "assert", "check"})
        near.offer(builtin);
    return near.hint();
}

std::string NameLookup::near_item(const std::string& owner,
                                  std::string_view member) const
{
    support::Closest near(member);
    const std::string prefix = owner + ".";
    offer_members(fn_sigs_, prefix, near);
    offer_members(const_decls_, prefix, near);
    offer_members(struct_decls_, prefix, near);
    offer_members(enum_decls_, prefix, near);
    offer_members(interface_decls_, prefix, near);
    offer_members(alias_decls_, prefix, near);
    if (const auto en = enum_decls_.find(owner); en != enum_decls_.end())
        for (const auto& variant : en->second->variants)
            near.offer(variant.name);
    return near.hint();
}

std::string NameLookup::near_type(std::string_view name,
                                  source::SourceSpan span) const
{
    support::Closest near(name);
    const std::string own =
        cur_module_prefix_.empty() ? std::string{} : cur_module_prefix_ + ".";
    offer_members(struct_decls_, own, near);
    offer_members(enum_decls_, own, near);
    offer_members(interface_decls_, own, near);
    offer_members(alias_decls_, own, near);
    if (const auto file = import_aliases_.find(span.start.file);
        file != import_aliases_.end())
        for (const auto& [alias, _] : file->second)
            near.offer(alias);
    for (const std::string_view builtin :
         {"bool", "char", "isize", "usize", "f32", "f64", "str", "bigint",
          "bigrat", "bigfloat", "Region", "Any", "RawPtr", "String", "Task",
          "Chan", "Union", "Option", "Result", "Ordering", "FmtBuf", "i8",
          "i16", "i32", "i64", "u8", "u16", "u32", "u64"})
        near.offer(builtin);
    return near.hint();
}

std::string NameLookup::near_member(TypeId owner,
                                    std::string_view member) const
{
    if (const auto* ptr = std::get_if<PointerType>(&mod_.types.get(owner).kind))
        owner = ptr->pointee;
    support::Closest near(member);
    const auto& kind = mod_.types.get(owner).kind;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        if (st->struct_id < mod_.structs.size())
            for (const auto& field : mod_.structs[st->struct_id].fields)
                near.offer(field.name);
        offer_members(fn_sigs_, st->name + ".", near);
        if (!st->origin.base.empty())
            offer_members(fn_sigs_, st->origin.base + ".", near);
    } else if (const auto* en = std::get_if<EnumType>(&kind)) {
        if (en->enum_id < mod_.enums.size())
            for (const auto& variant : mod_.enums[en->enum_id].variants)
                near.offer(variant.name);
        offer_members(fn_sigs_, en->name + ".", near);
        if (!en->origin.base.empty())
            offer_members(fn_sigs_, en->origin.base + ".", near);
    } else if (std::holds_alternative<StrType>(kind) ||
               std::holds_alternative<SliceType>(kind) ||
               std::holds_alternative<ArrayType>(kind)) {
        near.offer("len");
        if (std::holds_alternative<StrType>(kind))
            for (const std::string_view name :
                 {"get", "is_char_boundary", "char_start"})
                near.offer(name);
    } else if (mod_.types.is_fixed_int(owner)) {
        IntegerMethods::offer_names(near);
    }
    return near.hint();
}

} // namespace slang::sema
