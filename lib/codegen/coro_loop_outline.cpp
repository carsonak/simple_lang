/// @file
/// @brief Implementation of yield-free coroutine loop chunk outlining.

#include "coro_loop_outline.hpp"

#include "coro_loops.hpp"

#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/SetVector.h>
#include <llvm/ADT/SmallPtrSet.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/Dominators.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/ModRef.h>
#include <llvm/Transforms/Utils/CodeExtractor.h>
#include <llvm/Transforms/Utils/SSAUpdater.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace slang::codegen {

namespace {

/// @brief Reads a 64-bit bitmask stored in string attribute @p attr_name on @p fn.
[[nodiscard]] std::uint64_t read_param_mask(const llvm::Function& fn, std::string_view attr_name) {
  if (!fn.hasFnAttribute(attr_name))
    return 0;
  std::uint64_t mask = 0;
  if (fn.getFnAttribute(attr_name).getValueAsString().getAsInteger(10, mask))
    return 0;
  return mask;
}

/// @brief Tells whether @p call is a coroutine control/suspension call that cannot be outlined.
[[nodiscard]] bool is_coro_control_call(const llvm::CallBase& call) {
  const llvm::Function* callee = call.getCalledFunction();
  if (callee == nullptr)
    return false;
  const llvm::StringRef name = callee->getName();
  return name.starts_with("llvm.coro.") || name == llvm::StringRef(kShouldYieldFn.text()) ||
         name.starts_with("slang_rt_coro_");
}

/// @brief Tells whether @p loop contains any suspension, yield check, or dynamic alloca.
[[nodiscard]] bool loop_cannot_be_outlined(const llvm::Loop& loop) {
  for (const llvm::BasicBlock* block : loop.blocks()) {
    for (const llvm::Instruction& inst : *block) {
      if (llvm::isa<llvm::AllocaInst>(inst))
        return true;
      if (const auto* call = llvm::dyn_cast<llvm::CallBase>(&inst);
          call != nullptr && is_coro_control_call(*call)) {
        return true;
      }
    }
  }
  return false;
}

/// @brief Tells whether @p loop writes memory (stores or calls that may write memory).
///
/// Purely scalar or read-only loops already run near native speed inside coroutines and do not
/// benefit from outlining.
[[nodiscard]] bool loop_writes_memory(const llvm::Loop& loop) {
  for (const llvm::BasicBlock* block : loop.blocks()) {
    for (const llvm::Instruction& inst : *block) {
      if (llvm::isa<llvm::StoreInst, llvm::AtomicRMWInst, llvm::AtomicCmpXchgInst,
                    llvm::MemIntrinsic>(inst)) {
        return true;
      }
      if (const auto* call = llvm::dyn_cast<llvm::CallBase>(&inst)) {
        if (const auto* intr = llvm::dyn_cast<llvm::IntrinsicInst>(call)) {
          if (intr->isLifetimeStartOrEnd() || intr->isAssumeLikeIntrinsic())
            continue;
        }
        if (call->mayWriteToMemory())
          return true;
      }
    }
  }
  return false;
}

/// @brief Tells whether entry-block alloca @p ai never escapes @p fn by address or provenance.
///
/// Only allocas tagged with `kCoroNoCellLocalMd` qualify. Uses may load, store to the pointer
/// operand, compute in-bounds offsets, mark lifetimes, or pass the address to a `captures(none)`
/// non-`returned` call parameter.
[[nodiscard]] bool alloca_does_not_escape(const llvm::AllocaInst& ai, unsigned md_kind) {
  if (!ai.isStaticAlloca() || ai.getMetadata(md_kind) == nullptr)
    return false;
  llvm::SmallSetVector<const llvm::Value*, 16> worklist;
  worklist.insert(&ai);
  for (std::size_t idx = 0; idx < worklist.size(); ++idx) {
    const llvm::Value* ptr = worklist[idx];
    for (const llvm::Use& use : ptr->uses()) {
      const auto* user = llvm::dyn_cast<llvm::Instruction>(use.getUser());
      if (user == nullptr)
        return false;
      if (llvm::isa<llvm::LoadInst>(user))
        continue;
      if (llvm::isa<llvm::StoreInst>(user)) {
        if (use.getOperandNo() != llvm::StoreInst::getPointerOperandIndex())
          return false;
        continue;
      }
      if (llvm::isa<llvm::GetElementPtrInst, llvm::BitCastInst, llvm::AddrSpaceCastInst>(user)) {
        worklist.insert(user);
        continue;
      }
      if (const auto* intr = llvm::dyn_cast<llvm::IntrinsicInst>(user)) {
        if (intr->isLifetimeStartOrEnd() || intr->isAssumeLikeIntrinsic() ||
            llvm::isa<llvm::MemIntrinsic>(intr)) {
          continue;
        }
      }
      if (const auto* call = llvm::dyn_cast<llvm::CallBase>(user)) {
        if (!call->isArgOperand(&use))
          return false;
        const unsigned arg_no = call->getArgOperandNo(&use);
        if (call->doesNotCapture(arg_no) && !call->paramHasAttr(arg_no, llvm::Attribute::Returned))
          continue;
      }
      return false;
    }
  }
  return true;
}

/// @brief Alias properties proven for one pointer input of an outlined chunk helper.
struct PointerHint {
  bool noalias = false;
  bool readonly = false;
  bool no_capture = false;
  const llvm::AllocaInst* exact_alloca = nullptr;
};

/// @brief Computes proven alias hints for every input of a candidate chunk extraction.
/// @param inputs Candidate inputs from `CodeExtractor::findInputsOutputs`.
/// @param noalias_mask Bitmask of coroutine argument indices eligible for `noalias`.
/// @param readonly_mask Bitmask of coroutine argument indices eligible for `readonly`.
/// @param safe_allocas Entry-block allocas proven non-cell and non-escaping.
/// @param hints Out-vector parallel to @p inputs.
/// @return `true` when at least one input gains `noalias`.
[[nodiscard]] bool
classify_chunk_inputs(const llvm::SetVector<llvm::Value*>& inputs, std::uint64_t noalias_mask,
                      std::uint64_t readonly_mask,
                      const llvm::SmallPtrSetImpl<const llvm::AllocaInst*>& safe_allocas,
                      llvm::SmallVectorImpl<PointerHint>& hints) {
  hints.assign(inputs.size(), PointerHint{});

  // Count how many pointer inputs share each underlying base object so we never mark aliasing
  // inputs as `noalias`.
  llvm::DenseMap<const llvm::Value*, unsigned> base_counts;
  for (const llvm::Value* val : inputs) {
    if (!val->getType()->isPointerTy())
      continue;
    ++base_counts[val->stripInBoundsOffsets()];
  }

  bool any_noalias = false;
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    const llvm::Value* val = inputs[i];
    if (!val->getType()->isPointerTy())
      continue;
    const llvm::Value* base = val->stripInBoundsOffsets();
    if (base_counts.lookup(base) != 1)
      continue;

    if (const auto* arg = llvm::dyn_cast<llvm::Argument>(val)) {
      const unsigned arg_no = arg->getArgNo();
      if (arg_no < 64 && ((noalias_mask >> arg_no) & 1ULL) != 0) {
        hints[i].noalias = true;
        hints[i].readonly = ((readonly_mask >> arg_no) & 1ULL) != 0;
        any_noalias = true;
      }
    } else if (const auto* ai = llvm::dyn_cast<llvm::AllocaInst>(base);
               ai != nullptr && safe_allocas.contains(ai)) {
      hints[i].noalias = true;
      hints[i].no_capture = true;
      hints[i].exact_alloca = llvm::dyn_cast<llvm::AllocaInst>(val);
      any_noalias = true;
    }
  }
  return any_noalias;
}

/// @brief Applies proven parameter and function attributes to an extracted plain loop chunk.
void decorate_chunk(llvm::Function& chunk, const llvm::Function& parent,
                    const llvm::SetVector<llvm::Value*>& inputs,
                    const llvm::SetVector<llvm::Value*>& outputs,
                    const llvm::SmallVectorImpl<PointerHint>& hints) {
  llvm::LLVMContext& ctx = chunk.getContext();
  const llvm::DataLayout& layout = chunk.getParent()->getDataLayout();

  chunk.removeFnAttr(llvm::Attribute::PresplitCoroutine);
  chunk.removeFnAttr(kCoroNoAliasParamsAttr);
  chunk.removeFnAttr(kCoroReadOnlyParamsAttr);
  // Keep the helper distinct until ThinLTO has inlined std container indexing into it and hoisted
  // pointer/length reloads out of the loop.
  chunk.addFnAttr(llvm::Attribute::NoInline);

  for (llvm::Attribute::AttrKind kind :
       {llvm::Attribute::SanitizeAddress, llvm::Attribute::SanitizeThread}) {
    if (parent.hasFnAttribute(kind))
      chunk.addFnAttr(kind);
  }
  for (llvm::StringRef attr : {"target-cpu", "target-features", "probe-stack", "frame-pointer"}) {
    if (parent.hasFnAttribute(attr))
      chunk.addFnAttr(parent.getFnAttribute(attr));
  }

  for (std::size_t i = 0; i < inputs.size() && i < chunk.arg_size(); ++i) {
    const PointerHint& hint = hints[i];
    if (!hint.noalias)
      continue;
    const auto idx = static_cast<unsigned>(i);
    chunk.addParamAttr(idx, llvm::Attribute::NoAlias);
    chunk.addParamAttr(idx, llvm::Attribute::NonNull);
    if (hint.readonly)
      chunk.addParamAttr(idx, llvm::Attribute::ReadOnly);
    if (hint.no_capture) {
      chunk.addParamAttr(idx, llvm::Attribute::getWithCaptureInfo(ctx, llvm::CaptureInfo::none()));
    }
    if (hint.exact_alloca != nullptr) {
      const std::uint64_t bytes =
          layout.getTypeAllocSize(hint.exact_alloca->getAllocatedType()).getFixedValue();
      if (bytes != 0)
        chunk.addDereferenceableParamAttr(idx, bytes);
      chunk.addParamAttr(idx,
                         llvm::Attribute::getWithAlignment(ctx, hint.exact_alloca->getAlign()));
    }
  }

  // Output arguments are fresh stack slots allocated in `parent` exclusively for this call.
  const std::size_t out_start = inputs.size();
  for (std::size_t j = 0; j < outputs.size() && out_start + j < chunk.arg_size(); ++j) {
    const auto idx = static_cast<unsigned>(out_start + j);
    chunk.addParamAttr(idx, llvm::Attribute::NoAlias);
    chunk.addParamAttr(idx, llvm::Attribute::NonNull);
    chunk.addParamAttr(idx, llvm::Attribute::getWithCaptureInfo(ctx, llvm::CaptureInfo::none()));
  }
}

/// @brief Moves `CodeExtractor`'s output-parameter stores from inside loops to exit blocks.
///
/// `CodeExtractor` emits a store to each output pointer immediately after the instruction that
/// defines a live-out value (often inside the loop header or latch). Because loop bodies may call
/// `slang_rt_panic`, LICM cannot always sink those stores out of the loop, which blocks
/// vectorization and adds memory writes every iteration. Rewriting each output to store once right
/// before each `ret` in @p chunk removes all per-iteration output traffic.
void sink_output_stores(llvm::Function& chunk, std::size_t input_count, std::size_t output_count) {
  llvm::SmallVector<llvm::ReturnInst*, 4> returns;
  for (llvm::BasicBlock& bb : chunk) {
    if (auto* ret = llvm::dyn_cast<llvm::ReturnInst>(bb.getTerminator()))
      returns.push_back(ret);
  }
  if (returns.empty())
    return;

  for (std::size_t j = 0; j < output_count && input_count + j < chunk.arg_size(); ++j) {
    llvm::Argument* out_arg = chunk.getArg(static_cast<unsigned>(input_count + j));
    llvm::SmallVector<llvm::StoreInst*, 4> stores;
    llvm::Type* val_ty = nullptr;
    bool only_plain_stores = true;
    for (llvm::User* user : out_arg->users()) {
      auto* store = llvm::dyn_cast<llvm::StoreInst>(user);
      if (store == nullptr || store->getPointerOperand() != out_arg || store->isVolatile() ||
          store->isAtomic()) {
        only_plain_stores = false;
        break;
      }
      if (val_ty == nullptr)
        val_ty = store->getValueOperand()->getType();
      else if (val_ty != store->getValueOperand()->getType()) {
        only_plain_stores = false;
        break;
      }
      stores.push_back(store);
    }
    if (!only_plain_stores || stores.empty() || val_ty == nullptr)
      continue;

    llvm::SSAUpdater updater;
    updater.Initialize(val_ty, out_arg->getName());
    for (llvm::StoreInst* store : stores)
      updater.AddAvailableValue(store->getParent(), store->getValueOperand());

    // Only sink when every return block can receive a well-defined value (all paths dominate).
    llvm::SmallVector<llvm::Value*, 4> ret_vals;
    ret_vals.reserve(returns.size());
    bool all_defined = true;
    for (llvm::ReturnInst* ret : returns) {
      llvm::Value* v = updater.GetValueAtEndOfBlock(ret->getParent());
      if (v == nullptr || llvm::isa<llvm::UndefValue>(v)) {
        all_defined = false;
        break;
      }
      ret_vals.push_back(v);
    }
    if (!all_defined)
      continue;

    const llvm::Align align = stores.front()->getAlign();
    for (std::size_t r = 0; r < returns.size(); ++r) {
      auto* sunken = new llvm::StoreInst(ret_vals[r], out_arg, /*isVolatile=*/false, align,
                                         returns[r]->getIterator());
      sunken->setDebugLoc(returns[r]->getDebugLoc());
    }
    for (llvm::StoreInst* store : stores)
      store->eraseFromParent();
  }
}

/// @brief Removes `kCoroNoCellLocalMd` metadata from all entry-block allocas of @p fn.
void clear_local_metadata(llvm::Function& fn, unsigned md_kind) {
  for (llvm::Instruction& inst : fn.getEntryBlock()) {
    if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(&inst))
      ai->setMetadata(md_kind, nullptr);
  }
}

} // namespace

void outline_loop_chunks(llvm::Function& fn) {
  if (!fn.isPresplitCoroutine() || fn.empty())
    return;
  const unsigned md_kind = fn.getContext().getMDKindID(kCoroNoCellLocalMd);
  const std::uint64_t noalias_mask = read_param_mask(fn, kCoroNoAliasParamsAttr);
  const std::uint64_t readonly_mask = read_param_mask(fn, kCoroReadOnlyParamsAttr);

  llvm::SmallPtrSet<const llvm::AllocaInst*, 16> safe_allocas;
  for (const llvm::Instruction& inst : fn.getEntryBlock()) {
    if (const auto* ai = llvm::dyn_cast<llvm::AllocaInst>(&inst);
        ai != nullptr && alloca_does_not_escape(*ai, md_kind)) {
      safe_allocas.insert(ai);
    }
  }

  if (noalias_mask == 0 && safe_allocas.empty()) {
    clear_local_metadata(fn, md_kind);
    return;
  }

  // Collect headers of outermost yield-free, memory-writing loops before mutating the CFG.
  llvm::DominatorTree initial_dt(fn);
  const llvm::LoopInfo initial_li(initial_dt);
  llvm::SmallVector<llvm::BasicBlock*, 8> candidate_headers;
  llvm::SmallPtrSet<const llvm::Loop*, 8> covered;
  for (const llvm::Loop* loop : initial_li.getLoopsInPreorder()) {
    const llvm::Loop* parent = loop->getParentLoop();
    if (parent != nullptr && covered.contains(parent)) {
      covered.insert(loop);
      continue;
    }
    if (loop_cannot_be_outlined(*loop))
      continue;
    if (!loop_writes_memory(*loop))
      continue;
    covered.insert(loop);
    candidate_headers.push_back(loop->getHeader());
  }

  for (llvm::BasicBlock* header : candidate_headers) {
    llvm::DominatorTree dt(fn);
    const llvm::LoopInfo li(dt);
    const llvm::Loop* loop = li.getLoopFor(header);
    if (loop == nullptr || loop->getHeader() != header || loop_cannot_be_outlined(*loop))
      continue;

    llvm::SmallVector<llvm::BasicBlock*, 16> blocks;
    blocks.push_back(header);
    for (llvm::BasicBlock* bb : loop->blocks()) {
      if (bb != header)
        blocks.push_back(bb);
    }

    llvm::CodeExtractor extractor(blocks, &dt, /*AggregateArgs=*/false, nullptr, nullptr, nullptr,
                                  /*AllowVarArgs=*/false, /*AllowAlloca=*/false, nullptr,
                                  "loop.chunk");
    if (!extractor.isEligible())
      continue;

    llvm::SetVector<llvm::Value*> inputs;
    llvm::SetVector<llvm::Value*> outputs;
    const llvm::SetVector<llvm::Value*> no_sunk_allocas;
    extractor.findInputsOutputs(inputs, outputs, no_sunk_allocas);

    llvm::SmallVector<PointerHint, 16> hints;
    if (!classify_chunk_inputs(inputs, noalias_mask, readonly_mask, safe_allocas, hints))
      continue;

    const llvm::CodeExtractorAnalysisCache ceac(fn);
    inputs.clear();
    outputs.clear();
    llvm::Function* chunk = extractor.extractCodeRegion(ceac, inputs, outputs);
    if (chunk == nullptr)
      continue;

    // Recompute hints against the exact final `inputs` ordering returned by `extractCodeRegion`.
    hints.clear();
    (void)classify_chunk_inputs(inputs, noalias_mask, readonly_mask, safe_allocas, hints);
    decorate_chunk(*chunk, fn, inputs, outputs, hints);
    sink_output_stores(*chunk, inputs.size(), outputs.size());
  }

  clear_local_metadata(fn, md_kind);
}

void strip_coro_alias_hints(llvm::Module& module) {
  const unsigned md_kind = module.getContext().getMDKindID(kCoroNoCellLocalMd);
  for (llvm::Function& fn : module) {
    fn.removeFnAttr(kCoroNoAliasParamsAttr);
    fn.removeFnAttr(kCoroReadOnlyParamsAttr);
    if (!fn.empty())
      clear_local_metadata(fn, md_kind);
  }
}

} // namespace slang::codegen
