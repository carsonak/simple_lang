/// @file
/// @brief Calls that the compiler provides itself.

#include "module_analyzer.hpp"

#include "json_derive.hpp"
#include "place.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_builtin_call(const ast::IdentExpr& id,
                                   const ast::CallExpr& call,
                                   source::SourceSpan span)
{
    if (id.name == "size_of" && id.generic_args.size() == 1 &&
        call.args.empty()) {
        const TypeId target_ty = resolve_type(
            id.generic_args[0], *cur_type_env_, cur_owner_struct_);
        HirCall hc;
        hc.callee_name = "__slang_size_of";
        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
            .type = target_ty,
            .span = span,
            .kind = HirIntLit{.value = BigInt(0)},
        }));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.usize_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "active_region" && call.args.empty()) {
        cur_fn_->allocates = true;
        HirCall hc;
        hc.callee_name = "__slang_active_region";
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.intern_pointer(
                *mod_.types.resolve_builtin("u8"), true),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if ((id.name == "panic" || id.name == "assert") &&
        lookup_local(id.name) == nullptr)
        return lower_stop_call(id.name == "panic", call, span);
    if (id.name == "derive_to_json" && call.args.size() == 2)
        return lower_derive_to_json(call, span);
    if (id.name == "hash_value" && call.args.size() == 1) {
        auto val =
            lend_string(lower_expr(call.args[0], kInvalidTypeId));
        const auto& k = mod_.types.get(val->type).kind;
        if (val->type != mod_.types.error_ty() &&
            !has_bound(val->type, Bound::Hash) &&
            val->type != mod_.types.str_ty() &&
            val->type != mod_.types.bool_ty() &&
            !std::holds_alternative<SignedIntType>(k) &&
            !std::holds_alternative<UnsignedIntType>(k)) {
            diag_.report(
                Code::S0028,
                support::format("values of type '{}' cannot be hashed",
                            mod_.types.to_string(val->type)),
                span, "use str, bool, or a fixed-width integer as key");
        }
        HirCall hc;
        hc.callee_name = "__slang_hash_value";
        hc.args.push_back(std::move(val));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.u64_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    return nullptr;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_stop_call(bool is_panic, const ast::CallExpr& call,
                                source::SourceSpan span)
{
    if (call.args.size() != 1) {
        diag_.report(Code::S0016,
                     support::format("'{}' expects 1 argument(s), got {}",
                                     is_panic ? "panic" : "assert",
                                     call.args.size()),
                     span);
        for (const ast::Expr* arg : call.args)
            lower_expr(arg, kInvalidTypeId);
        return error_expr(span);
    }
    const TypeId want = is_panic ? mod_.types.str_ty() : mod_.types.bool_ty();
    auto arg = lower_expr(call.args[0], want);
    if (!is_type_compatible(arg->type, want)) {
        diag_.report(Code::S0010,
                     support::format("the argument of '{}' must be '{}', not '{}'",
                                     is_panic ? "panic" : "assert",
                                     mod_.types.to_string(want),
                                     mod_.types.to_string(arg->type)),
                     arg->span);
        return error_expr(span);
    }
    HirCall hc;
    hc.callee_name = is_panic ? "__slang_panic" : "__slang_assert";
    hc.returns_nothing = !is_panic;
    hc.args.push_back(std::move(arg));
    return std::make_unique<HirExpr>(HirExpr{
        .type = is_panic ? mod_.types.never_ty() : mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_raw_memory_call(const ast::IdentExpr& id,
                                      const ast::CallExpr& call,
                                      source::SourceSpan span)
{
    static constexpr std::array<std::string_view, 9> kRawMemory{
        "ptr_offset", "ptr_read",       "ptr_write",    "drop_in_place",
        "slice_from_raw", "str_from_raw", "slice_ptr", "str_ptr",
        "relocate_in_place"};
    if (std::ranges::find(kRawMemory, id.name) != kRawMemory.end())
        require_unsafe(support::format("'{}'", id.name), span);
    if (id.name == "ptr_offset" && call.args.size() == 2) {
        auto p = lower_expr(call.args[0], kInvalidTypeId);
        auto off = lower_expr(call.args[1], mod_.types.usize_ty());
        const TypeId res_ty = p->type;
        HirCall hc;
        hc.callee_name = "__slang_ptr_offset";
        hc.args.push_back(std::move(p));
        hc.args.push_back(std::move(off));
        return std::make_unique<HirExpr>(HirExpr{
            .type = res_ty,
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "ptr_read" && id.generic_args.size() == 1 &&
        call.args.size() == 1) {
        const TypeId target_ty = resolve_type(
            id.generic_args[0], *cur_type_env_, cur_owner_struct_);
        HirCall hc;
        hc.callee_name = "__slang_ptr_read";
        hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
        return std::make_unique<HirExpr>(HirExpr{
            .type = target_ty,
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "ptr_write" && id.generic_args.size() == 1 &&
        call.args.size() == 2) {
        const TypeId target_ty = resolve_type(
            id.generic_args[0], *cur_type_env_, cur_owner_struct_);
        HirCall hc;
        hc.callee_name = "__slang_ptr_write";
        hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
        hc.args.push_back(lower_expr(call.args[1], target_ty));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "drop_in_place" && id.generic_args.size() == 1 &&
        call.args.size() == 1) {
        // The second operand only carries the type; it is never evaluated.
        HirCall hc;
        hc.callee_name = "__slang_drop_in_place";
        hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
            .type = resolve_type(id.generic_args[0], *cur_type_env_,
                                 cur_owner_struct_),
            .span = span,
            .kind = HirIntLit{.value = BigInt(0)},
        }));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "relocate_in_place" &&
        id.generic_args.size() == 1 && call.args.size() == 3) {
        HirCall hc;
        hc.callee_name = "__slang_relocate_in_place";
        for (const ast::Expr* a : call.args)
            hc.args.push_back(lower_expr(a, kInvalidTypeId));
        // The last operand only carries the type; it is never evaluated.
        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
            .type = resolve_type(id.generic_args[0], *cur_type_env_,
                                 cur_owner_struct_),
            .span = span,
            .kind = HirIntLit{.value = BigInt(0)},
        }));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "slice_from_raw" && id.generic_args.size() == 1 &&
        call.args.size() == 2) {
        const TypeId elem_ty = resolve_type(
            id.generic_args[0], *cur_type_env_, cur_owner_struct_);
        HirCall hc;
        hc.callee_name = "__slang_slice_from_raw";
        hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
        hc.args.push_back(
            lower_expr(call.args[1], mod_.types.usize_ty()));
        const auto* from = std::get_if<PointerType>(
            &mod_.types.get(hc.args[0]->type).kind);
        const bool is_mut = from != nullptr && from->is_mut;
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.intern_slice(elem_ty, is_mut),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "str_from_raw" && call.args.size() == 2) {
        HirCall hc;
        hc.callee_name = "__slang_slice_from_raw";
        hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
        hc.args.push_back(
            lower_expr(call.args[1], mod_.types.usize_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.str_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if ((id.name == "slice_ptr" || id.name == "str_ptr") &&
        call.args.size() == 1) {
        auto s = lower_expr(call.args[0], id.name == "str_ptr"
                                              ? mod_.types.str_ty()
                                              : kInvalidTypeId);
        TypeId elem_ty = mod_.types.intern_unsigned(8);
        bool is_mut = false;
        if (const auto* sl =
                std::get_if<SliceType>(&mod_.types.get(s->type).kind)) {
            elem_ty = sl->elem;
            is_mut = sl->is_mut;
        }
        HirCall hc;
        hc.callee_name = "__slang_slice_ptr";
        hc.args.push_back(std::move(s));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.intern_pointer(elem_ty, is_mut),
            .span = span,
            .kind = std::move(hc),
        });
    }
    return nullptr;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_drop_call(const ast::CallExpr& call,
                                source::SourceSpan span)
{
    auto arg = lower_expr(call.args[0], kInvalidTypeId);
    if (arg->type != mod_.types.error_ty() &&
        !is_type_param(arg->type) &&
        !type_needs_drop(mod_, arg->type)) {
        diag_.report(
            Code::S0015,
            support::format(
                "cannot call drop() on trivial type '{}' (does not implement Drop)",
                mod_.types.to_string(arg->type)),
            span);
    }
    HirCall hc;
    hc.callee_name = "__slang_drop";
    hc.args.push_back(std::move(arg));
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_static_builtin_call(const ast::IdentExpr& id,
                                          std::string_view method,
                                          const ast::CallExpr& call,
                                          source::SourceSpan span)
{
    const std::string ename = resolve_local_or_qualified(id.name);
    if (ename == "Region" && method == "with_cap") {
        cur_fn_->allocates = true;
        HirCall hc;
        hc.callee_name = "slang_rt_region_with_cap";
        for (const ast::Expr* a : call.args)
            hc.args.push_back(lower_expr(a, mod_.types.usize_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.region_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (ename == "bigrat" && method == "from_i64" &&
        call.args.size() == 2) {
        HirCall hc;
        hc.callee_name = "slang_rt_bigrat_from_i64";
        hc.args.push_back(lower_expr(call.args[0], mod_.types.i64_ty()));
        hc.args.push_back(lower_expr(call.args[1], mod_.types.i64_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.bigrat_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (ename == "bigfloat" &&
        (method == "from_i64" || method == "from_f64" ||
         method == "from_bigint") &&
        call.args.size() == 2) {
        HirCall hc;
        hc.callee_name =
            support::format("slang_rt_bigfloat_{}", method);
        TypeId arg0_ty = mod_.types.i64_ty();
        if (method == "from_f64")
            arg0_ty = mod_.types.f64_ty();
        else if (method == "from_bigint")
            arg0_ty = mod_.types.bigint_ty();
        hc.args.push_back(lower_expr(call.args[0], arg0_ty));
        hc.args.push_back(lower_expr(call.args[1], mod_.types.i64_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.bigfloat_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    return nullptr;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_builtin_method(std::unique_ptr<HirExpr>& recv,
                                     TypeId recv_ty, std::string_view method,
                                     const ast::CallExpr& call,
                                     source::SourceSpan span)
{
    if (recv_ty == mod_.types.string_ty()) {
        if (auto out = lower_string_method(method, call.args, recv,
                                           span))
            return out;
    }
    if (recv_ty == mod_.types.region_ty() && method == "alloc" &&
        call.args.size() == 1)
        return lower_region_alloc(std::move(recv), call.args[0], span);
    // Built-in `.len()` on slice / array / str
    if (method == "len" && call.args.empty() &&
        (std::holds_alternative<SliceType>(mod_.types.get(recv_ty).kind) ||
         std::holds_alternative<ArrayType>(mod_.types.get(recv_ty).kind) ||
         std::holds_alternative<StrType>(mod_.types.get(recv_ty).kind))) {
        HirCall hc;
        hc.callee_name = "__slang_slice_len";
        hc.args.push_back(std::move(recv));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.usize_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    // Built-in `.as_bytes()` on `str`
    if (method == "as_bytes" && call.args.empty() &&
        std::holds_alternative<StrType>(mod_.types.get(recv_ty).kind)) {
        HirCall hc;
        hc.callee_name = "__slang_str_as_bytes";
        hc.args.push_back(std::move(recv));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.intern_slice(mod_.types.intern_unsigned(8)),
            .span = span,
            .kind = std::move(hc),
        });
    }
    // Built-in `.sqrt()` on `bigfloat`
    if (method == "sqrt" && call.args.empty() &&
        std::holds_alternative<BigFloatType>(mod_.types.get(recv_ty).kind)) {
        HirCall hc;
        hc.callee_name = "slang_rt_bigfloat_sqrt";
        hc.args.push_back(std::move(recv));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.bigfloat_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (std::holds_alternative<TaskType>(mod_.types.get(recv_ty).kind)) {
        static constexpr std::array<std::string_view, 3> kMethods{
            "is_done", "cancel", "detach"};
        if (std::ranges::find(kMethods, method) == kMethods.end() ||
            !call.args.empty()) {
            report_once(Code::S0030,
                        support::format("a task has no method '{}'", method),
                        span,
                        method == "wait" ? "write 'wait task'"
                                         : "it has is_done(), cancel(), and "
                                           "detach()");
            return error_expr(span);
        }
        HirCall hc;
        hc.callee_name = support::format("slang_rt_task_{}", method);
        hc.args.push_back(std::move(recv));
        return std::make_unique<HirExpr>(HirExpr{
            .type = method == "is_done" ? mod_.types.bool_ty()
                                        : mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    // `buf.write_str(s)` on `*mut FmtBuf`
    if (method == "write_str" && recv_ty == mod_.types.void_ty() &&
        call.args.size() == 1) {
        HirCall hc;
        hc.callee_name = "__slang_fmt_write_str";
        hc.args.push_back(std::move(recv));
        hc.args.push_back(lower_expr(call.args[0], mod_.types.str_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    return nullptr;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_string_method(std::string_view name,
                                    std::span<const ast::Expr* const> args,
                                    std::unique_ptr<HirExpr>& recv,
                                    source::SourceSpan span)
{
    const bool changes =
        name == "push_str" || name == "push_char" || name == "clear";
    const bool reads =
        name == "as_str" || name == "len" || name == "as_bytes";
    const std::size_t want = name == "push_str" || name == "push_char";
    if ((!changes && !reads) || args.size() != want)
        return nullptr;

    std::unique_ptr<HirExpr> target = std::move(recv);
    if (const auto* pt = std::get_if<PointerType>(
            &mod_.types.get(target->type).kind)) {
        const TypeId pointee = pt->pointee;
        const auto at = target->span;
        target = std::make_unique<HirExpr>(HirExpr{
            .type = pointee,
            .span = at,
            .kind = HirDeref{.target = std::move(target)},
        });
    }
    if (changes) {
        const ReadOnly why =
            find_read_only(mod_.types, *cur_fn_, target.get());
        if (!why.writable())
            report_once(Code::S0005,
                        support::format("'{}' changes a String that cannot be "
                                    "changed here", name),
                        span, "take a 'var' or a '*mut String'");
    }

    if (name == "clear")
        return string_call("clear", mod_.types.void_ty(),
                           std::move(target), span);
    if (changes) {
        const bool text = name == "push_str";
        auto out = string_call(text ? "push" : "push_char",
                               mod_.types.void_ty(), std::move(target),
                               span);
        std::get<HirCall>(out->kind).args.push_back(lower_expr(
            args[0], text ? mod_.types.str_ty() : mod_.types.char_ty()));
        return out;
    }
    auto view = lend_string(std::move(target));
    if (name == "as_str")
        return view;
    HirCall hc;
    hc.callee_name = name == "len" ? "__slang_slice_len"
                                   : "__slang_str_as_bytes";
    hc.args.push_back(std::move(view));
    return std::make_unique<HirExpr>(HirExpr{
        .type = name == "len"
                    ? mod_.types.usize_ty()
                    : mod_.types.intern_slice(mod_.types.intern_unsigned(8)),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_region_alloc(std::unique_ptr<HirExpr> recv,
                                   const ast::Expr* arg,
                                   source::SourceSpan span)
{
    if (!std::holds_alternative<PointerType>(
            mod_.types.get(recv->type).kind)) {
        report_once(Code::S0039,
                    "a stored Region must be activated before it can take "
                    "allocations",
                    span, "write 'region r(from: pool.&mut) { ... }'");
        return error_expr(span);
    }
    auto value = lower_expr(arg, kInvalidTypeId);
    const TypeId type = value->type;
    std::set<TypeId> seen;
    if (drop_sees_reference(type, seen))
        report_once(Code::S0044,
                    support::format("'{}' has a destructor and holds "
                                "references, so it cannot be kept in a "
                                "region",
                                mod_.types.to_string(type)),
                    span,
                    "a destructor could reach a value the region already "
                    "destroyed");
    HirCall hc;
    hc.callee_name = "__slang_region_alloc";
    hc.args.push_back(std::move(recv));
    hc.args.push_back(std::move(value));
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.intern_pointer(type, false),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_derive_to_json(const ast::CallExpr& call,
                                     source::SourceSpan span)
{
    const TypeId type = lower_expr(call.args[1], kInvalidTypeId)->type;
    TypeId pointee = type;
    while (const auto* ptr =
               std::get_if<PointerType>(&mod_.types.get(pointee).kind))
        pointee = ptr->pointee;
    // Errors were reported where they came from, and an unknown type is
    // derived in each instance.
    if (pointee == mod_.types.error_ty() || mentions_param(pointee))
        return error_expr(span);
    const JsonDeriveQueries queries{
        .generic_base = [this](TypeId id) -> std::string_view {
            const auto it = generic_origins_.find(id);
            return it == generic_origins_.end()
                       ? std::string_view{}
                       : std::string_view(it->second.base);
        },
        .first_arg = [this](TypeId id) {
            return generic_origins_.at(id).args.front();
        },
        .has_to_json = [this](std::string_view name) {
            return fn_sigs_.contains(support::format("{}.to_json", name));
        },
    };
    const auto derived = derive_json(derived_code_, mod_, queries,
                                     call.args[0], call.args[1], type, span);
    if (derived.code == nullptr) {
        diag_.report(
            Code::S0031,
            support::format("type '{}' cannot be written as JSON",
                        mod_.types.to_string(type)),
            requested_at_.value_or(span),
            "give it a method 'fun to_json![W: io.Writer](self: *Self, w: *mut json.JsonWriter![W]) -> Result![(), io.IoError]'");
        return error_expr(span);
    }
    auto env = *cur_type_env_;
    for (const auto& [name, id] : derived.type_names)
        env[name] = id;
    const auto* saved = std::exchange(cur_type_env_, &env);
    auto out = lower_expr(derived.code, kInvalidTypeId);
    cur_type_env_ = saved;
    return out;
}

} // namespace slang::sema
