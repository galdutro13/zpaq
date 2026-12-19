// Compile-time policy controls. These affect execution only on the arm64 backend.
#pragma once
#ifndef ZPAQ_A64_POLICY
#define ZPAQ_A64_POLICY 3
#endif
static_assert(ZPAQ_A64_POLICY >= 0 && ZPAQ_A64_POLICY <= 4);

// 0 interpreter, 1 immediate direct, 2 immediate optimized, 3 adaptive,
// 4 historical fixed warm-up from the buffered arm64 implementation.
#if ZPAQ_A64_POLICY <= 2
#ifndef ZPAQ_A64_IMMEDIATE
#define ZPAQ_A64_IMMEDIATE
#endif
#ifndef ZPAQ_A64_IMMEDIATE_P
#define ZPAQ_A64_IMMEDIATE_P
#endif
#if ZPAQ_A64_POLICY < 2
#ifndef ZPAQ_A64_VM_PASSES
#define ZPAQ_A64_VM_PASSES -1
#endif
#ifndef ZPAQ_A64_FUSION
#define ZPAQ_A64_FUSION 0
#endif
#elif !defined(ZPAQ_A64_VM_PASSES)
#define ZPAQ_A64_VM_PASSES 127
#endif
#endif

namespace libzpaq::a64 {
// Private codec direction bits agree with the two byte entry points.
inline constexpr unsigned encodeByte = 1, decodeByte = 2;
inline constexpr int compact = 1 << 29;
inline constexpr int postWarmup = 1 << 14;
}  // namespace libzpaq::a64
