/// @file
/// @brief Lowering of `select` and of channel methods.

#include "channels.hpp"

#include "integer_methods.hpp"
#include "zero_values.hpp"

#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"
#include "slang/support/format.hpp"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

namespace {
std::unique_ptr<HirExpr> name_of(LocalId local, std::string_view name, TypeId type,
                                 source::SourceSpan span)
{
    return std::make_unique<HirExpr>(HirExpr{
        .type = type,
        .span = span,
        .kind = HirLocalRef{.local_id = local, .name = std::string(name)},
    });
}
} // namespace

void Channels::lower_channel(const ast::Expr* channel, HirSelectArm& arm)
{
    arm.chan = a_.lower_expr(channel, kInvalidTypeId);
    arm.elem_type = a_.mod_.types.error_ty();
    if (const auto* type =
            std::get_if<ChanType>(&a_.mod_.types.get(arm.chan->type).kind))
        arm.elem_type = type->elem;
}

std::unique_ptr<HirStmt>
Channels::give_zero_when_closed(const HirSelectArm& arm, const ast::SelectArm& written)
{
    ZeroValues zeros(a_);
    auto zero = zeros.zero_value(arm.elem_type, written.span);
    if (!zeros.zero_takes_code(arm.elem_type))
        return nullptr; // the empty place it was received into has it already
    auto set_zero = std::make_unique<HirBlock>();
    set_zero->span = written.span;
    set_zero->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
        .span = written.span,
        .kind = HirAssign{.op = ast::AssignOp::Assign,
                          .target = name_of(arm.recv_local, written.recv_name,
                                            arm.elem_type, written.span),
                          .value = std::move(zero)},
    }));
    HirIf when_closed;
    when_closed.branches.push_back(HirIfBranch{
        .condition = std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.bool_ty(),
            .span = written.span,
            .kind = HirUnary{.op = ast::UnaryOp::Not,
                             .operand = name_of(arm.ok_local, written.ok_name,
                                                a_.mod_.types.bool_ty(), written.span)},
        }),
        .body = std::move(set_zero),
    });
    return std::make_unique<HirStmt>(HirStmt{
        .span = written.span,
        .kind = HirExprStmt{.expr = std::make_unique<HirExpr>(HirExpr{
                                .type = a_.mod_.types.void_ty(),
                                .span = written.span,
                                .kind = std::move(when_closed),
                            })},
    });
}

void Channels::lower_receive_arm(const ast::SelectArm& written, HirSelectArm& arm,
                                 YieldInfo& yields)
{
    const auto declare = [&](std::string_view name, TypeId type) {
        return a_.declare_local(name, type, true, false, written.span, std::nullopt,
                                std::nullopt, std::nullopt);
    };
    a_.push_scope({}, false, false, std::nullopt, &yields);
    if (!written.recv_name.empty())
        arm.recv_local = declare(written.recv_name, arm.elem_type);
    std::unique_ptr<HirStmt> zero;
    if (!written.ok_name.empty()) {
        arm.ok_local = declare(written.ok_name, a_.mod_.types.bool_ty());
        if (arm.recv_local != kInvalidLocalId)
            zero = give_zero_when_closed(arm, written);
    }
    arm.body = a_.lower_block(written.body, {}, false, false, std::nullopt, &yields);
    if (zero != nullptr)
        arm.body->stmts.insert(arm.body->stmts.begin(), std::move(zero));
    a_.pop_scope();
}

std::unique_ptr<HirExpr> Channels::lower_select(const ast::SelectExpr& select,
                                                TypeId expected, source::SourceSpan span)
{
    a_.cur_fn_->is_suspending = true;
    HirSelect lowered;
    YieldInfo yields{.type = expected};
    for (const ast::SelectArm& written : select.arms) {
        HirSelectArm arm;
        switch (written.kind) {
        case ast::SelectArmKind::Recv:
            arm.kind = HirSelectArmKind::Recv;
            lower_channel(written.chan, arm);
            lower_receive_arm(written, arm, yields);
            break;
        case ast::SelectArmKind::Send:
            arm.kind = HirSelectArmKind::Send;
            if (const auto* name = std::get_if<ast::IdentExpr>(&written.chan->kind);
                name != nullptr && a_.lookup_local(name->name) == nullptr) {
                a_.report_once(diag::Code::S0006,
                               support::format("unknown channel '{}'", name->name),
                               written.chan->span,
                               support::format("to receive, write 'const {} <- ...'",
                                               name->name));
                arm.chan = a_.error_expr(written.chan->span);
                arm.elem_type = a_.mod_.types.error_ty();
            } else {
                lower_channel(written.chan, arm);
            }
            arm.send_val = a_.lower_expr(written.send_val, arm.elem_type);
            arm.body =
                a_.lower_block(written.body, {}, false, false, std::nullopt, &yields);
            break;
        case ast::SelectArmKind::Default:
            arm.kind = HirSelectArmKind::Default;
            arm.body =
                a_.lower_block(written.body, {}, false, false, std::nullopt, &yields);
            break;
        }
        lowered.arms.push_back(std::move(arm));
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.result_type(yields), .span = span, .kind = std::move(lowered)});
}

std::unique_ptr<HirBlock> Channels::block_that_yields(bool value, source::SourceSpan span)
{
    auto block = std::make_unique<HirBlock>();
    block->span = span;
    block->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
        .span = span,
        .kind = HirYield{.value = std::make_unique<HirExpr>(
                             HirExpr{.type = a_.mod_.types.bool_ty(),
                                     .span = span,
                                     .kind = HirBoolLit{.value = value}})},
    }));
    return block;
}

std::unique_ptr<HirExpr> Channels::lower_method(std::unique_ptr<HirExpr> channel,
                                                std::string_view method,
                                                const ast::CallExpr& call,
                                                source::SourceSpan span)
{
    const TypeId element =
        std::get<ChanType>(a_.mod_.types.get(channel->type).kind).elem;
    const bool sends = method == "try_send";
    const bool receives = method == "try_recv";
    if (!sends && !receives && method != "close" && method != "is_closed") {
        a_.report_once(diag::Code::S0030,
                       support::format("a channel has no method '{}'", method), span,
                       "it has close(), is_closed(), try_send(value), and try_recv()");
        return a_.error_expr(span);
    }
    if (const std::size_t wanted = sends ? 1 : 0; call.args.size() != wanted) {
        a_.report_once(diag::Code::S0016,
                       support::format("'{}' takes {} argument(s), got {}", method, wanted,
                                       call.args.size()),
                       span);
        return a_.error_expr(span);
    }
    if (sends) {
        // A `select` with a default, so that all rules for sent values hold.
        HirSelect select;
        HirSelectArm send;
        send.kind = HirSelectArmKind::Send;
        send.elem_type = element;
        send.chan = std::move(channel);
        send.send_val = a_.lower_expr(call.args[0], element);
        send.body = block_that_yields(true, span);
        select.arms.push_back(std::move(send));
        HirSelectArm otherwise;
        otherwise.kind = HirSelectArmKind::Default;
        otherwise.body = block_that_yields(false, span);
        select.arms.push_back(std::move(otherwise));
        a_.cur_fn_->is_suspending = true;
        return std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.bool_ty(), .span = span, .kind = std::move(select)});
    }
    TypeId result = a_.mod_.types.void_ty();
    if (method == "is_closed")
        result = a_.mod_.types.bool_ty();
    else if (receives)
        result = IntegerMethods(a_).option_of(element, span);
    HirCall lowered;
    lowered.callee_name = support::format("slang_rt_chan_{}", method);
    lowered.args.push_back(std::move(channel));
    return std::make_unique<HirExpr>(
        HirExpr{.type = result, .span = span, .kind = std::move(lowered)});
}

} // namespace slang::sema
