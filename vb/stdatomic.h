/* single-CPU stand-in for <stdatomic.h> (the engine only uses atomic_flag locks) */
#ifndef VB_STDATOMIC_H
#define VB_STDATOMIC_H
typedef struct { volatile char v; } atomic_flag;
#define ATOMIC_FLAG_INIT { 0 }
static inline int atomic_flag_test_and_set(volatile atomic_flag *f) { int o = f->v; f->v = 1; return o; }
static inline void atomic_flag_clear(volatile atomic_flag *f) { f->v = 0; }
#endif
