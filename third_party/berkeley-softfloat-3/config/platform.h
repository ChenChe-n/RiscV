/* Portable SoftFloat platform configuration for cvm.
 * Keep compiler-specific acceleration opt-ins disabled here; the upstream
 * Linux-RISCV64 platform.h assumes GCC intrinsics and is not host portable.
 */
#ifndef CVM_SOFTFLOAT_PLATFORM_H
#define CVM_SOFTFLOAT_PLATFORM_H

#include <stdint.h>

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__) && \
    (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define LITTLEENDIAN 1
#elif defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
      (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
/* SoftFloat's primitiveTypes.h selects its big-endian layout without this. */
#elif defined(_WIN32)
#define LITTLEENDIAN 1
#else
#error "Unable to determine host byte order for Berkeley SoftFloat"
#endif

#if defined(_MSC_VER)
#define INLINE static inline
#elif defined(__GNUC_STDC_INLINE__)
#define INLINE static inline
#else
#define INLINE extern inline
#endif

#endif /* CVM_SOFTFLOAT_PLATFORM_H */

