/* Native replacement for the decomp's include/assert.h.
 *
 * The decomp's static_asserts pin the original 32-bit x86 layouts (sizeof/offsetof). Natively,
 * pointers are 64-bit and layouts differ, so those checks are compiled out unless
 * BW1_X86_LAYOUT_ASSERTS is defined (only meaningful for an ILP32 target). */
#include_next <assert.h>

#if defined(__cplusplus) && !defined(BW1_X86_LAYOUT_ASSERTS)
#undef static_assert
#define static_assert(...) static_assert(true, "")
#endif
