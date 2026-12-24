/// @file
/// @brief The stack switches for x86-64 and 64-bit ARM.

#include "stack_switch.hpp"

#include <cstdint>

#if defined(SLANG_SIM_USE_UCONTEXT)

// fiber.cpp asks the system.

#elif defined(__x86_64__)

// NOLINTNEXTLINE(portability-no-assembler): nothing else can change the stack
asm(R"(
    .pushsection .text
    .globl slang_sim_switch_stack
    .type slang_sim_switch_stack, @function
slang_sim_switch_stack:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret
    .size slang_sim_switch_stack, .-slang_sim_switch_stack
    .popsection
)");

void* slang::rt::sim::prepare_stack(void* top, void (*entry)()) {
  // Six registers and where to return to. Above it a null return address, where a printed stack
  // ends. It also puts the stack where a function expects it: 8 bytes past a multiple of 16.
  auto* const words = static_cast<std::uintptr_t*>(top);
  words[-2] = reinterpret_cast<std::uintptr_t>(entry);
  return words - 8;
}

#elif defined(__aarch64__)

// A new stack begins in slang_sim_begin_stack. It clears the return address, where a printed stack
// ends, which `ret` cannot do since it jumps to just that register.
// NOLINTNEXTLINE(portability-no-assembler): as above
asm(R"(
    .pushsection .text
    .globl slang_sim_switch_stack
    .type slang_sim_switch_stack, %function
slang_sim_switch_stack:
    stp x29, x30, [sp, #-160]!
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    stp x25, x26, [sp, #64]
    stp x27, x28, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mov x9, sp
    str x9, [x0]
    mov sp, x1
    ldp x19, x20, [sp, #16]
    ldp x21, x22, [sp, #32]
    ldp x23, x24, [sp, #48]
    ldp x25, x26, [sp, #64]
    ldp x27, x28, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    ldp x29, x30, [sp], #160
    ret
    .size slang_sim_switch_stack, .-slang_sim_switch_stack

    .globl slang_sim_begin_stack
    .type slang_sim_begin_stack, %function
slang_sim_begin_stack:
    mov x30, xzr
    br x19
    .size slang_sim_begin_stack, .-slang_sim_begin_stack
    .popsection
)");

/// @brief First code on a new stack: calls what is in x19. Not for C++.
extern "C" void slang_sim_begin_stack();

void* slang::rt::sim::prepare_stack(void* top, void (*entry)()) {
  // The 160 bytes that the switch takes back; the registers not named here start with 0.
  auto* const registers = static_cast<std::uintptr_t*>(top) - 20;
  registers[1] = reinterpret_cast<std::uintptr_t>(&slang_sim_begin_stack); // x30
  registers[2] = reinterpret_cast<std::uintptr_t>(entry);                  // x19
  return registers;
}

#endif
