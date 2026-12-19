// Call an AAPCS64 leaf with up to eight integer arguments. Seed and verify
// every callee-saved integer register and the low halves of v8 through v15.
// The reserved platform register is never used.
.text
.p2align 2
.globl _zpaq_test_abi
_zpaq_test_abi:
  stp x29, x30, [sp, #-176]!
  mov x29, sp
  stp x19, x20, [sp, #16]
  stp x21, x22, [sp, #32]
  stp x23, x24, [sp, #48]
  stp x25, x26, [sp, #64]
  stp x27, x28, [sp, #80]
  stp d8, d9, [sp, #96]
  stp d10, d11, [sp, #112]
  stp d12, d13, [sp, #128]
  stp d14, d15, [sp, #144]
  str x2, [sp, #160]
  mov x16, x0
  mov x9, x1
  ldp x0, x1, [x9]
  ldp x2, x3, [x9, #16]
  ldp x4, x5, [x9, #32]
  ldp x6, x7, [x9, #48]
  mov x19, #-19
  mov x20, #-20
  mov x21, #-21
  mov x22, #-22
  mov x23, #-23
  mov x24, #-24
  mov x25, #-25
  mov x26, #-26
  mov x27, #-27
  mov x28, #-28
  fmov d8, x19
  fmov d9, x20
  fmov d10, x21
  fmov d11, x22
  fmov d12, x23
  fmov d13, x24
  fmov d14, x25
  fmov d15, x26
  blr x16
  ldr x16, [sp, #160]
  str x0, [x16]
  mov x10, sp
  mov w0, #1
  cmp x29, x10
  b.ne 1f
  tst x10, #15
  b.ne 1f
  mov w0, #2
  cmn x19, #19
  b.ne 1f
  cmn x20, #20
  b.ne 1f
  cmn x21, #21
  b.ne 1f
  cmn x22, #22
  b.ne 1f
  cmn x23, #23
  b.ne 1f
  cmn x24, #24
  b.ne 1f
  cmn x25, #25
  b.ne 1f
  cmn x26, #26
  b.ne 1f
  cmn x27, #27
  b.ne 1f
  cmn x28, #28
  b.ne 1f
  mov w0, #3
  fmov x10, d8
  cmn x10, #19
  b.ne 1f
  fmov x10, d9
  cmn x10, #20
  b.ne 1f
  fmov x10, d10
  cmn x10, #21
  b.ne 1f
  fmov x10, d11
  cmn x10, #22
  b.ne 1f
  fmov x10, d12
  cmn x10, #23
  b.ne 1f
  fmov x10, d13
  cmn x10, #24
  b.ne 1f
  fmov x10, d14
  cmn x10, #25
  b.ne 1f
  fmov x10, d15
  cmn x10, #26
  b.ne 1f
  mov w0, #0
1:
  ldp d14, d15, [sp, #144]
  ldp d12, d13, [sp, #128]
  ldp d10, d11, [sp, #112]
  ldp d8, d9, [sp, #96]
  ldp x27, x28, [sp, #80]
  ldp x25, x26, [sp, #64]
  ldp x23, x24, [sp, #48]
  ldp x21, x22, [sp, #32]
  ldp x19, x20, [sp, #16]
  ldp x29, x30, [sp], #176
  ret
