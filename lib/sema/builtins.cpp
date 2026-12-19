/// @file
/// @brief Calls that the compiler provides itself.

#include "arguments.hpp"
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
    if ((id.name == "size_of" || id.name == "align_of") &&
        id.generic_args.size() == 1 && call.args.empty()) {
        const TypeId target_ty = resolve_type(
            id.generic_args[0], *cur_type_env_, cur_owner_struct_);
        HirCall hc;
        hc.callee_name =
            id.name == "size_of" ? "__slang_size_of" : "__slang_align_of";
        hc.type_arg = target_ty;
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.usize_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "type_name" && id.generic_args.size() == 1 &&
        call.args.empty()) {
        const TypeId type = resolve_type(id.generic_args[0], *cur_type_env_,
                                         cur_owner_struct_);
        return std::make_unique<HirExpr>(
            HirExpr{.type = mod_.types.str_ty(),
                    .span = span,
                    .kind = HirStringLit{.value = mod_.types.to_code(type)}});
    }
    if (id.name == "active_region" && call.args.empty()) {
        cur_fn_->allocates = true;
        HirCall hc;
        hc.callee_name = "__slang_active_region";
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.raw_ptr_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if ((id.name == "panic" || id.name == "assert" || id.name == "check") &&
        lookup_local(id.name) == nullptr)
        return lower_stop_call(id.name, call, span);
    if (id.name == "derive_to_json" && call.args.size() == 2)
        return lower_derive_to_json(call, span);
    return nullptr;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_stop_call(std::string_view name, const ast::CallExpr& call,
                                source::SourceSpan span)
{
    const bool is_panic = name == "panic";
    if (name == "check" && !test_files_.contains(span.start.file)) {
        diag_.report(Code::S0045,
                     "'check' is only for files named '*_test.sl'", span,
                     "'assert' stops the program, also outside of tests");
        return error_expr(span);
    }
    CallSite site{.args = call.args, .span = span};
    if (is_panic ? !bind_builtin_arguments(site, {"message"}, {}, name,
                                           derived_code_, diag_)
                 : !bind_builtin_arguments(site, {"condition"}, {"msg"}, name,
                                           derived_code_, diag_))
        return error_expr(span);
    HirCall hc;
    hc.callee_name = support::format("__slang_{}", name);
    hc.returns_nothing = !is_panic;
    for (const ast::Expr* arg : site.args) {
        if (arg == nullptr)
            continue;
        const TypeId want = is_panic || !hc.args.empty()
                                ? mod_.types.str_ty()
                                : mod_.types.bool_ty();
        auto value = lower_expr(arg, want);
        if (want == mod_.types.str_ty())
            value = lend_string(std::move(value)); // A message is only printed.
        if (!is_type_compatible(value->type, want)) {
            diag_.report(
                Code::S0010,
                support::format("this argument of '{}' must be '{}', not '{}'",
                                name, mod_.types.to_string(want),
                                mod_.types.to_string(value->type)),
                value->span);
            return error_expr(span);
        }
        hc.args.push_back(std::move(value));
    }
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
    static constexpr std::array<std::string_view, 10> kRawMemory{
        "ptr_offset", "ptr_read",       "ptr_write",    "drop_in_place",
        "slice_from_raw", "str_from_raw", "slice_ptr", "str_ptr",
        "relocate_in_place", "forget"};
    if (std::ranges::find(kRawMemory, id.name) == kRawMemory.end())
        return nullptr;
    if (!require_unsafe(support::format("'{}'", id.name), span))
        return error_expr(span);
    const auto address = [&](const ast::Expr* arg) {
        const TypeId want = mod_.types.raw_ptr_ty();
        auto value = lower_expr(arg, want);
        if (value->type == want || value->type == mod_.types.error_ty())
            return value;
        report_once(Code::S0010,
                    support::format("'{}' takes a 'RawPtr', not '{}'", id.name,
                                    mod_.types.to_string(value->type)),
                    value->span, "convert it with 'as RawPtr'");
        return error_expr(value->span);
    };
    if (id.name == "ptr_offset" && call.args.size() == 2) {
        auto p = address(call.args[0]);
        auto off = lower_expr(call.args[1], mod_.types.usize_ty());
        HirCall hc;
        hc.callee_name = "__slang_ptr_offset";
        hc.args.push_back(std::move(p));
        hc.args.push_back(std::move(off));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.raw_ptr_ty(),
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
        hc.args.push_back(address(call.args[0]));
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
        hc.args.push_back(address(call.args[0]));
        hc.args.push_back(lower_expr(call.args[1], target_ty));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "drop_in_place" && id.generic_args.size() == 1 &&
        call.args.size() == 1) {
        HirCall hc;
        hc.callee_name = "__slang_drop_in_place";
        hc.args.push_back(address(call.args[0]));
        hc.type_arg = resolve_type(id.generic_args[0], *cur_type_env_,
                                   cur_owner_struct_);
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "forget" && call.args.size() == 1) {
        HirCall hc;
        hc.callee_name = "__slang_forget";
        hc.args.push_back(lower_expr(call.args[0], kInvalidTypeId));
        hc.returns_nothing = true;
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
            hc.args.push_back(address(a));
        hc.type_arg = resolve_type(id.generic_args[0], *cur_type_env_,
                                   cur_owner_struct_);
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
        hc.args.push_back(address(call.args[0]));
        hc.args.push_back(
            lower_expr(call.args[1], mod_.types.usize_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.intern_slice(elem_ty, true),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "str_from_raw" && call.args.size() == 2) {
        HirCall hc;
        hc.callee_name = "__slang_slice_from_raw";
        hc.args.push_back(address(call.args[0]));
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
        HirCall hc;
        hc.callee_name = "__slang_slice_ptr";
        hc.args.push_back(std::move(s));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.raw_ptr_ty(),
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
    if (ename == "str" && method == "from_utf8")
        return build_direct_call("std.core.text_of", nullptr,
                                 CallSite{.args = call.args,
                                          .options = call.options,
                                          .span = span});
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
    if (recv_ty == mod_.types.region_ty() && method == "alloc" &&
        call.args.size() == 1)
        return lower_region_alloc(std::move(recv), call.args[0], span);
    const auto value_of = [this](std::unique_ptr<HirExpr> e) {
        const bool is_pointer = std::holds_alternative<PointerType>(
            mod_.types.get(e->type).kind);
        return is_pointer ? deref(std::move(e)) : std::move(e);
    };
    // Built-in `.len()` on slice / array / str
    if (method == "len" && call.args.empty() &&
        (std::holds_alternative<SliceType>(mod_.types.get(recv_ty).kind) ||
         std::holds_alternative<ArrayType>(mod_.types.get(recv_ty).kind) ||
         std::holds_alternative<StrType>(mod_.types.get(recv_ty).kind))) {
        HirCall hc;
        hc.callee_name = "__slang_slice_len";
        hc.args.push_back(value_of(std::move(recv)));
        return std::make_unique<HirExpr>(HirExpr{
            .type = mod_.types.usize_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    // Cutting text without stopping the program: `get`, `is_char_boundary`
    // and `char_start` of `str` are functions of `std.core`.
    if (std::holds_alternative<StrType>(mod_.types.get(recv_ty).kind)) {
        static constexpr std::array<std::pair<std::string_view, std::string_view>, 5>
            kTextMethods{{{"get", "std.core.text_get"},
                          {"is_char_boundary", "std.core.text_is_boundary"},
                          {"char_start", "std.core.text_char_start"},
                          {"to_i64", "std.core.text_to_i64"},
                          {"to_u64", "std.core.text_to_u64"}}};
        for (const auto& [name, target] : kTextMethods) {
            if (method != name)
                continue;
            const std::size_t wanted =
                name == "get" ? 2 : (name.starts_with("to_") ? 0 : 1);
            const auto sig = fn_sigs_.find(std::string(target));
            if (call.args.size() != wanted || sig == fn_sigs_.end()) {
                report_once(Code::S0016,
                            wanted == 0
                                ? support::format("'{}' takes nothing", name)
                                : support::format("'{}' takes {} number(s) of bytes",
                                                  name, wanted),
                            span);
                return error_expr(span);
            }
            HirCall hc;
            hc.callee_name = std::string(target);
            hc.args.push_back(value_of(std::move(recv)));
            for (const ast::Expr* arg : call.args)
                hc.args.push_back(lower_expr(arg, mod_.types.usize_ty()));
            return std::make_unique<HirExpr>(HirExpr{
                .type = sig->second.ret_type,
                .span = span,
                .kind = std::move(hc),
            });
        }
    }
    // `num()` and `den()` of a `bigrat`, `bit_len()` of a `bigint`.
    {
        const auto& rk = mod_.types.get(recv_ty).kind;
        const bool rat = std::holds_alternative<BigRatType>(rk) &&
                         (method == "num" || method == "den");
        const bool bits = std::holds_alternative<BigIntType>(rk) && method == "bit_len";
        if ((rat || bits) && call.args.empty()) {
            HirCall hc;
            hc.callee_name = bits ? "slang_rt_bigint_bit_len"
                                  : support::format("slang_rt_bigrat_{}", method);
            hc.args.push_back(value_of(std::move(recv)));
            return std::make_unique<HirExpr>(HirExpr{
                .type = bits ? mod_.types.usize_ty() : mod_.types.bigint_ty(),
                .span = span,
                .kind = std::move(hc),
            });
        }
    }
    // Built-in `.sqrt()` on `bigfloat`
    if (method == "sqrt" && call.args.empty() &&
        std::holds_alternative<BigFloatType>(mod_.types.get(recv_ty).kind)) {
        HirCall hc;
        hc.callee_name = "slang_rt_bigfloat_sqrt";
        hc.args.push_back(value_of(std::move(recv)));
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
        hc.args.push_back(value_of(std::move(recv)));
        return std::make_unique<HirExpr>(HirExpr{
            .type = method == "is_done" ? mod_.types.bool_ty()
                                        : mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    return nullptr;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::view_string(std::unique_ptr<HirExpr> target, bool as_bytes,
                            source::SourceSpan span)
{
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
    auto view = lend_string(std::move(target));
    if (!as_bytes)
        return view;
    HirCall hc;
    hc.callee_name = "__slang_str_as_bytes";
    hc.args.push_back(std::move(view));
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.intern_slice(mod_.types.intern_unsigned(8)),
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
