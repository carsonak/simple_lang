/// @file
/// @brief Calls that the compiler provides itself.

#include "arguments.hpp"
#include "builtins.hpp"
#include "bounds.hpp"
#include "calls.hpp"
#include "channels.hpp"
#include "constants.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"

#include "json_derive.hpp"
#include "place.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"
#include "slang/support/target_features.hpp"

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
#include "slang/diag/codes.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"

namespace slang::sema {

using namespace slang::hir;

std::unique_ptr<HirExpr>
Builtins::lower_builtin_call(const ast::IdentExpr& id,
                                   const ast::CallExpr& call,
                                   source::SourceSpan span)
{
    if ((id.name == "size_of" || id.name == "align_of") &&
        id.generic_args.size() == 1 && call.args.empty()) {
        const TypeId target_ty = a_.resolve_type(
            id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
        HirCall hc;
        hc.callee_name =
            id.name == "size_of" ? "__slang_size_of" : "__slang_align_of";
        hc.type_arg = target_ty;
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.usize_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "type_name" && id.generic_args.size() == 1 &&
        call.args.empty()) {
        const TypeId type = a_.resolve_type(id.generic_args[0], *a_.cur_type_env_,
                                         a_.cur_owner_struct_);
        return std::make_unique<HirExpr>(
            HirExpr{.type = a_.mod_.types.str_ty(),
                    .span = span,
                    .kind = HirStringLit{.value = a_.mod_.types.to_code(type)}});
    }
    if (id.name == "active_region" && call.args.empty()) {
        a_.cur_fn_->allocates = true;
        HirCall hc;
        hc.callee_name = "__slang_active_region";
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.raw_ptr_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if ((id.name == "target_has" || id.name == "cpu_has") &&
        a_.lookup_local(id.name) == nullptr) {
        if (!id.generic_args.empty()) {
            a_.diag_.report(
                Code::S0009,
                support::format("'{}' expects 0 type arguments, got {}",
                                id.name, id.generic_args.size()),
                span);
            return a_.error_expr(span);
        }
        if (call.args.size() != 1) {
            a_.diag_.report(
                Code::S0016,
                support::format("'{}' expects 1 argument, got {}", id.name,
                                call.args.size()),
                span);
            return a_.error_expr(span);
        }
        const auto val = Constants(a_).eval_const_expr(
            call.args[0], a_.mod_.types.str_ty());
        const auto* feat = val ? std::get_if<std::string>(&*val) : nullptr;
        if (feat == nullptr) {
            a_.diag_.report(
                Code::S0003,
                support::format("'{}' requires a compile-time feature name string",
                                id.name),
                call.args[0]->span,
                support::format("write for example '{}(\"avx2\")'", id.name));
            return a_.error_expr(span);
        }
        if (!support::is_known_target_feature(*feat)) {
            support::Closest near(*feat);
            support::offer_target_features(near);
            a_.diag_.report(
                Code::S0013,
                support::format("unknown target feature '{}'", *feat),
                call.args[0]->span, near.hint());
            return a_.error_expr(span);
        }
        if (id.name == "target_has") {
            return std::make_unique<HirExpr>(HirExpr{
                .type = a_.mod_.types.bool_ty(),
                .span = span,
                .kind = HirBoolLit{
                    .value = a_.cur_target_features_.contains(*feat)},
            });
        }
        HirCall hc;
        hc.callee_name = "__slang_cpu_has";
        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.str_ty(),
            .span = call.args[0]->span,
            .kind = HirStringLit{.value = *feat},
        }));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.bool_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if ((id.name == "panic" || id.name == "assert" || id.name == "check") &&
        a_.lookup_local(id.name) == nullptr)
        return lower_stop_call(id.name, call, span);
    if (id.name == "derive_to_json" && call.args.size() == 2)
        return lower_derive_to_json(call, span);
    return nullptr;
}

std::unique_ptr<HirExpr>
Builtins::lower_stop_call(std::string_view name, const ast::CallExpr& call,
                                source::SourceSpan span)
{
    const bool is_panic = name == "panic";
    if (name == "check" && !a_.test_files_.contains(span.start.file)) {
        a_.diag_.report(Code::S0045,
                     "'check' is only for files named '*_test.sl'", span,
                     "'assert' stops the program, also outside of tests");
        return a_.error_expr(span);
    }
    CallSite site{.args = call.args, .span = span};
    if (is_panic ? !bind_builtin_arguments(site, {"message"}, {}, name,
                                           a_.derived_code_, a_.diag_)
                 : !bind_builtin_arguments(site, {"condition"}, {"msg"}, name,
                                           a_.derived_code_, a_.diag_))
        return a_.error_expr(span);
    HirCall hc;
    hc.callee_name = support::format("__slang_{}", name);
    hc.returns_nothing = !is_panic;
    for (const ast::Expr* arg : site.args) {
        if (arg == nullptr)
            continue;
        const TypeId want = is_panic || !hc.args.empty()
                                ? a_.mod_.types.str_ty()
                                : a_.mod_.types.bool_ty();
        auto value = a_.lower_expr(arg, want);
        if (want == a_.mod_.types.str_ty())
            value = a_.lend_string(std::move(value)); // A message is only printed.
        if (!a_.is_type_compatible(value->type, want)) {
            a_.diag_.report(
                Code::S0010,
                support::format("this argument of '{}' must be '{}', not '{}'",
                                name, a_.mod_.types.to_string(want),
                                a_.mod_.types.to_string(value->type)),
                value->span);
            return a_.error_expr(span);
        }
        hc.args.push_back(std::move(value));
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = is_panic ? a_.mod_.types.never_ty() : a_.mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
Builtins::lower_raw_memory_call(const ast::IdentExpr& id,
                                      const ast::CallExpr& call,
                                      source::SourceSpan span)
{
    static constexpr std::array<std::string_view, 10> kRawMemory{
        "ptr_offset", "ptr_read",       "ptr_write",    "drop_in_place",
        "slice_from_raw", "str_from_raw", "slice_ptr", "str_ptr",
        "relocate_in_place", "forget"};
    if (std::ranges::find(kRawMemory, id.name) == kRawMemory.end())
        return nullptr;
    if (!a_.require_unsafe(support::format("'{}'", id.name), span))
        return a_.error_expr(span);
    const auto address = [&](const ast::Expr* arg) {
        const TypeId want = a_.mod_.types.raw_ptr_ty();
        auto value = a_.lower_expr(arg, want);
        if (value->type == want || value->type == a_.mod_.types.error_ty())
            return value;
        a_.report_once(Code::S0010,
                    support::format("'{}' takes a 'RawPtr', not '{}'", id.name,
                                    a_.mod_.types.to_string(value->type)),
                    value->span, "convert it with 'as RawPtr'");
        return a_.error_expr(value->span);
    };
    if (id.name == "ptr_offset" && call.args.size() == 2) {
        auto p = address(call.args[0]);
        auto off = a_.lower_expr(call.args[1], a_.mod_.types.usize_ty());
        HirCall hc;
        hc.callee_name = "__slang_ptr_offset";
        hc.args.push_back(std::move(p));
        hc.args.push_back(std::move(off));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.raw_ptr_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "ptr_read" && id.generic_args.size() == 1 &&
        call.args.size() == 1) {
        const TypeId target_ty = a_.resolve_type(
            id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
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
        const TypeId target_ty = a_.resolve_type(
            id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
        HirCall hc;
        hc.callee_name = "__slang_ptr_write";
        hc.args.push_back(address(call.args[0]));
        hc.args.push_back(a_.lower_expr(call.args[1], target_ty));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "drop_in_place" && id.generic_args.size() == 1 &&
        call.args.size() == 1) {
        HirCall hc;
        hc.callee_name = "__slang_drop_in_place";
        hc.args.push_back(address(call.args[0]));
        hc.type_arg = a_.resolve_type(id.generic_args[0], *a_.cur_type_env_,
                                   a_.cur_owner_struct_);
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "forget" && call.args.size() == 1) {
        HirCall hc;
        hc.callee_name = "__slang_forget";
        hc.args.push_back(a_.lower_expr(call.args[0], kInvalidTypeId));
        hc.returns_nothing = true;
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.void_ty(),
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
        hc.type_arg = a_.resolve_type(id.generic_args[0], *a_.cur_type_env_,
                                   a_.cur_owner_struct_);
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "slice_from_raw" && id.generic_args.size() == 1 &&
        call.args.size() == 2) {
        const TypeId elem_ty = a_.resolve_type(
            id.generic_args[0], *a_.cur_type_env_, a_.cur_owner_struct_);
        HirCall hc;
        hc.callee_name = "__slang_slice_from_raw";
        hc.args.push_back(address(call.args[0]));
        hc.args.push_back(
            a_.lower_expr(call.args[1], a_.mod_.types.usize_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.intern_slice(elem_ty, true),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (id.name == "str_from_raw" && call.args.size() == 2) {
        HirCall hc;
        hc.callee_name = "__slang_slice_from_raw";
        hc.args.push_back(address(call.args[0]));
        hc.args.push_back(
            a_.lower_expr(call.args[1], a_.mod_.types.usize_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.str_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if ((id.name == "slice_ptr" || id.name == "str_ptr") &&
        call.args.size() == 1) {
        auto s = a_.lower_expr(call.args[0], id.name == "str_ptr"
                                              ? a_.mod_.types.str_ty()
                                              : kInvalidTypeId);
        HirCall hc;
        hc.callee_name = "__slang_slice_ptr";
        hc.args.push_back(std::move(s));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.raw_ptr_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    return nullptr;
}

std::unique_ptr<HirExpr>
Builtins::lower_drop_call(const ast::CallExpr& call,
                                source::SourceSpan span)
{
    auto arg = a_.lower_expr(call.args[0], kInvalidTypeId);
    if (arg->type != a_.mod_.types.error_ty() &&
        !a_.is_type_param(arg->type) &&
        !type_needs_drop(a_.mod_, arg->type)) {
        a_.diag_.report(
            Code::S0015,
            support::format(
                "cannot call drop() on trivial type '{}' (does not implement Drop)",
                a_.mod_.types.to_string(arg->type)),
            span);
    }
    HirCall hc;
    hc.callee_name = "__slang_drop";
    hc.args.push_back(std::move(arg));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
Builtins::lower_static_builtin_call(const ast::IdentExpr& id,
                                          std::string_view method,
                                          const ast::CallExpr& call,
                                          source::SourceSpan span)
{
    const std::string ename = a_.resolve_local_or_qualified(id.name);
    if (ename == "str" && method == "from_utf8")
        return Calls(a_).build_direct_call("std.core.text_of", nullptr,
                                 CallSite{.args = call.args,
                                          .options = call.options,
                                          .span = span});
    if (ename == "Task" && (method == "all" || method == "race"))
        return lower_task_group_call(method, call, span);
    if (ename == "bigrat" && method == "from_i64" &&
        call.args.size() == 2) {
        HirCall hc;
        hc.callee_name = "slang_rt_bigrat_from_i64";
        hc.args.push_back(a_.lower_expr(call.args[0], a_.mod_.types.i64_ty()));
        hc.args.push_back(a_.lower_expr(call.args[1], a_.mod_.types.i64_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.bigrat_ty(),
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
        TypeId arg0_ty = a_.mod_.types.i64_ty();
        if (method == "from_f64")
            arg0_ty = a_.mod_.types.f64_ty();
        else if (method == "from_bigint")
            arg0_ty = a_.mod_.types.bigint_ty();
        hc.args.push_back(a_.lower_expr(call.args[0], arg0_ty));
        hc.args.push_back(a_.lower_expr(call.args[1], a_.mod_.types.i64_ty()));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.bigfloat_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    return nullptr;
}

std::unique_ptr<HirExpr>
Builtins::lower_builtin_method(std::unique_ptr<HirExpr>& recv,
                                     TypeId recv_ty, std::string_view method,
                                     const ast::CallExpr& call,
                                     source::SourceSpan span)
{
    if (recv_ty == a_.mod_.types.region_ty() && method == "alloc" &&
        call.args.size() == 1)
        return lower_region_alloc(std::move(recv), call.args[0], span);
    const auto value_of = [this](std::unique_ptr<HirExpr> e) {
        const bool is_pointer = std::holds_alternative<PointerType>(
            a_.mod_.types.get(e->type).kind);
        return is_pointer ? a_.deref(std::move(e)) : std::move(e);
    };
    // Built-in `.len()` on slice / array / str
    if (method == "len" && call.args.empty() &&
        (std::holds_alternative<SliceType>(a_.mod_.types.get(recv_ty).kind) ||
         std::holds_alternative<ArrayType>(a_.mod_.types.get(recv_ty).kind) ||
         std::holds_alternative<StrType>(a_.mod_.types.get(recv_ty).kind))) {
        HirCall hc;
        hc.callee_name = "__slang_slice_len";
        hc.args.push_back(value_of(std::move(recv)));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.usize_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    // Cutting text without stopping the program: `get`, `is_char_boundary`
    // and `char_start` of `str` are functions of `std.core`.
    if (std::holds_alternative<StrType>(a_.mod_.types.get(recv_ty).kind)) {
        static constexpr std::array<std::pair<std::string_view, std::string_view>, 3>
            kTextMethods{{{"get", "std.core.text_get"},
                          {"is_char_boundary", "std.core.text_is_boundary"},
                          {"char_start", "std.core.text_char_start"}}};
        for (const auto& [name, target] : kTextMethods) {
            if (method != name)
                continue;
            const std::size_t wanted = name == "get" ? 2 : 1;
            const auto sig = a_.fn_sigs_.find(std::string(target));
            if (call.args.size() != wanted || sig == a_.fn_sigs_.end()) {
                a_.report_once(Code::S0016,
                            support::format("'{}' takes {} number(s) of bytes",
                                            name, wanted),
                            span);
                return a_.error_expr(span);
            }
            HirCall hc;
            hc.callee_name = std::string(target);
            hc.args.push_back(value_of(std::move(recv)));
            for (const ast::Expr* arg : call.args)
                hc.args.push_back(a_.lower_expr(arg, a_.mod_.types.usize_ty()));
            return std::make_unique<HirExpr>(HirExpr{
                .type = sig->second.ret_type,
                .span = span,
                .kind = std::move(hc),
            });
        }
    }
    // `num()` and `den()` of a `bigrat`, `bit_len()` of a `bigint`.
    {
        const auto& rk = a_.mod_.types.get(recv_ty).kind;
        const bool rat = std::holds_alternative<BigRatType>(rk) &&
                         (method == "num" || method == "den");
        const bool bits = std::holds_alternative<BigIntType>(rk) && method == "bit_len";
        if ((rat || bits) && call.args.empty()) {
            HirCall hc;
            hc.callee_name = bits ? "slang_rt_bigint_bit_len"
                                  : support::format("slang_rt_bigrat_{}", method);
            hc.args.push_back(value_of(std::move(recv)));
            return std::make_unique<HirExpr>(HirExpr{
                .type = bits ? a_.mod_.types.usize_ty() : a_.mod_.types.bigint_ty(),
                .span = span,
                .kind = std::move(hc),
            });
        }
    }
    // Built-in `.sqrt()` on `bigfloat`
    if (method == "sqrt" && call.args.empty() &&
        std::holds_alternative<BigFloatType>(a_.mod_.types.get(recv_ty).kind)) {
        HirCall hc;
        hc.callee_name = "slang_rt_bigfloat_sqrt";
        hc.args.push_back(value_of(std::move(recv)));
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.bigfloat_ty(),
            .span = span,
            .kind = std::move(hc),
        });
    }
    if (std::holds_alternative<ChanType>(a_.mod_.types.get(recv_ty).kind) &&
        method != "dup")
        return Channels(a_).lower_method(value_of(std::move(recv)), method, call, span);
    if (std::holds_alternative<TaskType>(a_.mod_.types.get(recv_ty).kind))
        return lower_task_method(value_of(std::move(recv)), method, call, span);
    return nullptr;
}

std::unique_ptr<HirExpr>
Builtins::lower_task_group_call(std::string_view method, const ast::CallExpr& call,
                                source::SourceSpan span)
{
    const std::string in_std = method == "all" ? "std.collections.all_tasks"
                                               : "std.collections.first_of_tasks";
    if (!a_.fn_sigs_.contains(in_std)) {
        a_.report_once(Code::S0030,
                       support::format("'Task.{}' needs a 'Vec' of tasks", method), span,
                       "import std.collections");
        return a_.error_expr(span);
    }
    return Calls(a_).build_direct_call(
        in_std, nullptr,
        CallSite{.args = call.args, .options = call.options, .span = span});
}

std::unique_ptr<HirExpr>
Builtins::lower_task_method(std::unique_ptr<HirExpr> task, std::string_view method,
                            const ast::CallExpr& call, source::SourceSpan span)
{
    if (method == "wait_timeout") {
        const std::string in_std = "std.time.wait_timeout";
        if (!a_.fn_sigs_.contains(in_std)) {
            a_.report_once(Code::S0030, "'wait_timeout' needs a length of time", span,
                           "import std.time, and give it for example time.seconds(1)");
            return a_.error_expr(span);
        }
        const TypeId result =
            std::get<TaskType>(a_.mod_.types.get(task->type).kind).result;
        const std::string target =
            Generics(a_).instantiate_generic_fun(in_std, {result}, span);
        if (target.empty())
            return a_.error_expr(span);
        // The task is an ordinary first parameter there, not a `self`, and is moved.
        if (auto* const name = std::get_if<HirLocalRef>(&task->kind)) {
            a_.local_states_[name->local_id].moved = true;
            name->is_move = true;
        }
        CallSite site{.args = call.args, .span = span};
        if (!bind_arguments(site, a_.fn_sigs_.at(target).ast->params.subspan(1), false,
                            method, a_.derived_code_, a_.diag_))
            return a_.error_expr(span);
        return Calls(a_).build_direct_call(target, std::move(task), std::move(site));
    }
    // Only for the function above, which says what a time limit is.
    const bool is_timed =
        method == "is_done_within" && a_.cur_module_prefix_.starts_with("std.");
    static constexpr std::array<std::string_view, 3> kMethods{"is_done", "cancel",
                                                              "detach"};
    if (!is_timed && (std::ranges::find(kMethods, method) == kMethods.end() ||
                      !call.args.empty())) {
        a_.report_once(Code::S0030,
                       support::format("a task has no method '{}'", method), span,
                       method == "wait" ? "write 'wait task'"
                                        : "it has is_done(), cancel(), detach(), and "
                                          "wait_timeout(time)");
        return a_.error_expr(span);
    }
    if (method == "cancel" || is_timed)
        a_.cur_fn_->is_suspending = true;
    HirCall hc;
    hc.callee_name = is_timed ? "slang_rt_task_done_within"
                              : support::format("slang_rt_task_{}", method);
    hc.args.push_back(std::move(task));
    if (is_timed)
        hc.args.push_back(a_.lower_expr(call.args[0], a_.mod_.types.i64_ty()));
    return std::make_unique<HirExpr>(HirExpr{
        .type = method == "is_done" || is_timed ? a_.mod_.types.bool_ty()
                                                : a_.mod_.types.void_ty(),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
Builtins::view_string(std::unique_ptr<HirExpr> target, bool as_bytes,
                            source::SourceSpan span)
{
    if (const auto* pt = std::get_if<PointerType>(
            &a_.mod_.types.get(target->type).kind)) {
        const TypeId pointee = pt->pointee;
        const auto at = target->span;
        target = std::make_unique<HirExpr>(HirExpr{
            .type = pointee,
            .span = at,
            .kind = HirDeref{.target = std::move(target)},
        });
    }
    auto view = a_.lend_string(std::move(target));
    if (!as_bytes)
        return view;
    HirCall hc;
    hc.callee_name = "__slang_str_as_bytes";
    hc.args.push_back(std::move(view));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.intern_slice(a_.mod_.types.intern_unsigned(8)),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
Builtins::lower_region_alloc(std::unique_ptr<HirExpr> recv,
                                   const ast::Expr* arg,
                                   source::SourceSpan span)
{
    if (!std::holds_alternative<PointerType>(
            a_.mod_.types.get(recv->type).kind)) {
        a_.report_once(Code::S0039,
                    "a stored Region must be activated before it can take "
                    "allocations",
                    span, "write 'region r(from: pool.&mut) { ... }'");
        return a_.error_expr(span);
    }
    auto value = a_.lower_expr(arg, kInvalidTypeId);
    const TypeId type = value->type;
    std::set<TypeId> seen;
    if (a_.drop_sees_reference(type, seen))
        a_.report_once(Code::S0044,
                    support::format("'{}' has a destructor and holds "
                                "references, so it cannot be kept in a "
                                "region",
                                a_.mod_.types.to_string(type)),
                    span,
                    "a destructor could reach a value the region already "
                    "destroyed");
    HirCall hc;
    hc.callee_name = "__slang_region_alloc";
    hc.args.push_back(std::move(recv));
    hc.args.push_back(std::move(value));
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.intern_pointer(type, false),
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
Builtins::lower_derive_to_json(const ast::CallExpr& call,
                                     source::SourceSpan span)
{
    const TypeId type = a_.lower_expr(call.args[1], kInvalidTypeId)->type;
    TypeId pointee = type;
    while (const auto* ptr =
               std::get_if<PointerType>(&a_.mod_.types.get(pointee).kind))
        pointee = ptr->pointee;
    // Errors were reported where they came from, and an unknown type is
    // derived in each instance.
    if (pointee == a_.mod_.types.error_ty() || Bounds(a_).mentions_param(pointee))
        return a_.error_expr(span);
    const JsonDeriveQueries queries{
        .generic_base = [this](TypeId id) -> std::string_view {
            const auto it = a_.generic_origins_.find(id);
            return it == a_.generic_origins_.end()
                       ? std::string_view{}
                       : std::string_view(it->second.base);
        },
        .first_arg = [this](TypeId id) {
            return a_.generic_origins_.at(id).args.front();
        },
        .has_to_json = [this](std::string_view name) {
            return a_.fn_sigs_.contains(support::format("{}.to_json", name));
        },
    };
    const auto derived = derive_json(a_.derived_code_, a_.mod_, queries,
                                     call.args[0], call.args[1], type, span);
    if (derived.code == nullptr) {
        a_.diag_.report(
            Code::S0031,
            support::format("type '{}' cannot be written as JSON",
                        a_.mod_.types.to_string(type)),
            a_.requested_at_.value_or(span),
            "give it a method 'fun to_json![W: io.Writer](self: *Self, w: *mut json.JsonWriter![W]) -> Result![(), io.IoError]'");
        return a_.error_expr(span);
    }
    auto env = *a_.cur_type_env_;
    for (const auto& [name, id] : derived.type_names)
        env[name] = id;
    const auto* saved = std::exchange(a_.cur_type_env_, &env);
    auto out = a_.lower_expr(derived.code, kInvalidTypeId);
    a_.cur_type_env_ = saved;
    return out;
}

} // namespace slang::sema
