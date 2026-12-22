/// @file
/// @brief Channels and `select`.
///
/// Values travel as their bytes: the runtime copies them between slots in the frames of
/// sender and receiver, and never looks inside. A value that could not be sent, because
/// the coroutine was cancelled or another arm of a `select` was faster, is destroyed here.
#ifndef SLANG_LIB_CODEGEN_CHANNEL_EMITTER_HPP
#define SLANG_LIB_CODEGEN_CHANNEL_EMITTER_HPP

#include "emitter_state.hpp"

#include "slang/hir/expressions.hpp"

#include <llvm/IR/Instructions.h>
#include <llvm/IR/Value.h>

#include <vector>

namespace slang::codegen {

class IrEmitter;

/// @brief Emits what programs do with channels.
class ChannelEmitter {
public:
    /// @brief Constructs the part.
    /// @param emitter Owning IR emitter.
    explicit ChannelEmitter(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Emits making a channel.
    /// @param capacity Values it holds, `i64`; 0 hands over directly.
    /// @param element Type of its values.
    /// @return The channel.
    llvm::Value* emit_new(llvm::Value* capacity, TypeId element);

    /// @brief Emits `ch <- value`.
    /// @param channel The channel, borrowed.
    /// @param value The value, which this takes.
    /// @param element Its type.
    void emit_send(llvm::Value* channel, llvm::Value* value, TypeId element);

    /// @brief Emits receiving into a slot.
    /// @param channel The channel, borrowed.
    /// @param element Type of its values.
    /// @param slot Slot of that type; null for void.
    /// @return `i1`: whether there was a value, false when the channel has ended.
    llvm::Value* emit_receive_into(llvm::Value* channel, TypeId element,
                                   llvm::Value* slot);

    /// @brief Emits `<-ch`. Traps when the channel has ended.
    /// @param channel The channel, borrowed.
    /// @param element Type of its values.
    /// @return The value, or null for void.
    llvm::Value* emit_receive(llvm::Value* channel, TypeId element);

    /// @brief Emits `ch.try_recv()`.
    /// @param channel The channel.
    /// @param element Type of its values.
    /// @param option `Option![element]`.
    /// @return The option.
    llvm::Value* emit_try_receive(llvm::Value* channel, TypeId element, TypeId option);

    /// @brief Emits a `select` expression.
    /// @param select The expression.
    /// @param result Its type.
    /// @return Its value, or null for void.
    llvm::Value* emit_select(const HirSelect& select, TypeId result);

private:
    /// @brief One arm that is no default, while a `select` is emitted.
    struct Arm {
        const HirSelectArm* hir = nullptr;
        llvm::Value* fields = nullptr;      ///< its SelectArm in the frame
        llvm::AllocaInst* value = nullptr;  ///< slot of its value; null for void
    };

    llvm::AllocaInst* value_slot(TypeId element);
    std::vector<Arm> emit_arms(const HirSelect& select, llvm::Value*& arms);
    void drop_unsent(const std::vector<Arm>& arms, const Arm* sent);
    void bind_received(const Arm& arm);

    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CHANNEL_EMITTER_HPP
