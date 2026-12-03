#pragma once
// Adapter for wasm3's m3_host_posix.h (only m3_core.c sees this header).
// OpenBSD pthread_stackseg_np reports the HIGH end of the current stack.
// Do NOT use pthread_attr_setstack: OpenBSD can remap the supplied stack.
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <pthread_np.h>
#include <stdint.h>

static inline int perlinM3GetCurrentAttr(pthread_t thread, pthread_attr_t* attr) {
    if (!pthread_equal(thread, pthread_self()))
        return EINVAL;
    return pthread_attr_init(attr);
}
static inline int perlinM3GetCurrentStack(const pthread_attr_t* attr, void** base, size_t* size) {
    (void)attr;
    stack_t stack = {0};
    int error = pthread_stackseg_np(pthread_self(), &stack);
    if (error)
        return error;
    uintptr_t top = (uintptr_t)stack.ss_sp;
    if (!top || !stack.ss_size || stack.ss_size > top)
        return EINVAL;
    *base = (void*)(top - stack.ss_size);
    *size = stack.ss_size;
    return 0;
}
#define pthread_getattr_np perlinM3GetCurrentAttr
#define pthread_attr_getstack perlinM3GetCurrentStack
