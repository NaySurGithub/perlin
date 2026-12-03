#pragma once

// Forced include for wasm3's opcode/entry translation units on Android ARMv7.
// The pinned wasm3 uses musttail for dispatch through an operation pointer.
// LLVM 18's ARM backend cannot guarantee such calls with stack arguments
// (e.g. op_MemInit64). Normal sibling-call optimisation remains enabled.
// A non-tail dispatch must not be allowed to exhaust the real C stack.
#include "m3_env.h"
#include "m3_exec_defs.h"

#if M3_HAS_TAIL_CALL || d_m3CanTailCall || d_m3PreloadNextOp || \
    d_m3EnableOpProfiling || d_m3EnableOpTracing || !M3_HAS_THREAD_LOCAL || \
    !d_m3HasFloat || d_m3MaxNativeStack <= 0
#error "ARM32 wasm3 dispatch requires the pinned guarded fallback configuration"
#endif

// Constant expressions run with a null memory header, so they do not have a
// runtime stackLimit. Their instruction set cannot call/loop/branch. Execute
// them in a small iterative dispatcher instead of accumulating native frames.
// This keeps long valid extended constant expressions usable without adding a
// native frame per operation.
typedef struct PerlinWasm3ConstDispatch {
    pc_t pc;
    m3stack_t sp;
    m3reg_t r0;
    f64 fp0;
} PerlinWasm3ConstDispatch;
extern M3_THREAD_LOCAL PerlinWasm3ConstDispatch* perlinWasm3ConstDispatch;
extern const char perlinWasm3ConstContinue;

static inline __attribute__((always_inline)) m3ret_t
perlinWasm3CheckedDispatch(d_m3OpSig, const void* nativeFrame)
{
    if (M3_LIKELY(_mem != NULL)) {
        // The upstream entry points set the budget and preserve it on re-entry.
        // Compare integer addresses; the native stack is not a C array object.
        const void* limit = m3MemRuntime(_mem)->stackLimit;
        if (M3_UNLIKELY(!limit || (uintptr_t)nativeFrame < (uintptr_t)limit))
            return m3Err_trapStackOverflow;
        return ((IM3Operation)(*_pc))(_pc + 1, d_m3OpArgs);
    }

    PerlinWasm3ConstDispatch* state = perlinWasm3ConstDispatch;
    if (!state)
        return m3Err_trapStackOverflow;
    state->pc = _pc;
    state->sp = _sp;
    state->r0 = _r0;
    state->fp0 = _fp0;
    return &perlinWasm3ConstContinue;
}

static inline m3ret_t perlinWasm3RunCode(d_m3OpSig)
{
    if (_mem)
        return perlinWasm3CheckedDispatch(d_m3OpAllArgs, m3_NativeStackPtr());

    PerlinWasm3ConstDispatch state = {_pc, _sp, _r0, _fp0};
    PerlinWasm3ConstDispatch* previous = perlinWasm3ConstDispatch;
    perlinWasm3ConstDispatch = &state;
    m3ret_t result;
    do {
        pc_t pc = state.pc;
        result = ((IM3Operation)(*pc))(pc + 1, state.sp, NULL, state.r0, state.fp0);
    } while (result == &perlinWasm3ConstContinue);
    perlinWasm3ConstDispatch = previous;
    return result;
}

// These macros are consumed by the opcode definitions in m3_exec.h. They also
// cover the nested body dispatches in op_Loop/op_TryTable. RunCode is a static
// inline from m3_exec_defs.h; redirect subsequent call sites, not its definition.
#undef nextOpImpl
#undef jumpOpImpl
#define nextOpImpl() perlinWasm3CheckedDispatch(_pc, d_m3OpArgs, m3_NativeStackPtr())
#define jumpOpImpl(PC) perlinWasm3CheckedDispatch((pc_t)(PC), d_m3OpArgs, m3_NativeStackPtr())
#define RunCode perlinWasm3RunCode
