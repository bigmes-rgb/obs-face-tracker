#pragma once
#include <pthread.h>
static inline long os_atomic_inc_long(volatile long *v){ return __atomic_add_fetch(v,1,__ATOMIC_SEQ_CST); }
static inline long os_atomic_dec_long(volatile long *v){ return __atomic_sub_fetch(v,1,__ATOMIC_SEQ_CST); }
static inline long os_atomic_load_long(const volatile long *v){ return __atomic_load_n(v,__ATOMIC_SEQ_CST); }
