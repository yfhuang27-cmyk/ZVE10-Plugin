/* ZV-E10 libObj.so 美颜/柔肤探针 Thumb-2 原序言跳板
 *
 * 5 个目标函数入口前 8 字节均为非 PC 相对指令，逐条复现后经 bx r12 跳回 target+8。
 * C 代码以标准 AAPCS 函数指针方式调用 `zvp_beauty_orig_*`：跳板执行原序言压栈/建帧后
 * 跳入 target+8，原函数末尾的 pop {..., pc} 会直接返回给 C 调用者，栈完全平衡。
 * 所有跳板仅用 r12(ip) 做间接跳转，不触碰入参寄存器 r0..r3。
 */
.syntax unified
.thumb
.section .text

.balign 4
.global zvp_beauty_orig_begin
.hidden zvp_beauty_orig_begin
.type zvp_beauty_orig_begin, %function
.thumb_func
zvp_beauty_orig_begin:
    push.w  {r4, r5, r6, r7, r8, sb, lr}
    sub     sp, #0x2c
    add     r7, sp, #0x10
    ldr.w   r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_beauty_resume_begin

.balign 4
.global zvp_beauty_orig_pack76
.hidden zvp_beauty_orig_pack76
.type zvp_beauty_orig_pack76, %function
.thumb_func
zvp_beauty_orig_pack76:
    push    {r4, r5, r6, r7, lr}
    sub     sp, #0x1c
    add     r7, sp, #8
    mov     r5, r0
    ldr.w   r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_beauty_resume_pack76

.balign 4
.global zvp_beauty_orig_pin_param
.hidden zvp_beauty_orig_pin_param
.type zvp_beauty_orig_pin_param, %function
.thumb_func
zvp_beauty_orig_pin_param:
    push    {r4, r5, r6, r7, lr}
    sub     sp, #0x14
    add     r7, sp, #8
    mov     r6, r0
    ldr.w   r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_beauty_resume_pin_param

.balign 4
.global zvp_beauty_orig_thin
.hidden zvp_beauty_orig_thin
.type zvp_beauty_orig_thin, %function
.thumb_func
zvp_beauty_orig_thin:
    push.w  {r4, r5, r6, r7, r8, sb, sl, fp, lr}
    sub     sp, #0x24
    add     r7, sp, #0x10
    ldr.w   r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_beauty_resume_thin

.balign 4
.global zvp_beauty_orig_ss_conv
.hidden zvp_beauty_orig_ss_conv
.type zvp_beauty_orig_ss_conv, %function
.thumb_func
zvp_beauty_orig_ss_conv:
    push    {r3, r4, r5, r6, r7, lr}
    add     r7, sp, #0
    mov     r5, r0
    mov     r4, r1
    ldr.w   r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_beauty_resume_ss_conv

.balign 4
.global zvp_beauty_orig_cmp
.hidden zvp_beauty_orig_cmp
.type zvp_beauty_orig_cmp, %function
.thumb_func
zvp_beauty_orig_cmp:
    push.w  {r4, r5, r6, r7, r8, lr}
    sub     sp, #8
    add     r7, sp, #8
    ldr.w   r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_beauty_resume_cmp

.balign 4
.global zvp_beauty_orig_layout
.hidden zvp_beauty_orig_layout
.type zvp_beauty_orig_layout, %function
.thumb_func
zvp_beauty_orig_layout:
    push    {r4, r5, r7, lr}
    sub     sp, #0x28
    add     r7, sp, #8
    mov     r4, r0
    ldr.w   r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_beauty_resume_layout

.balign 4
.global zvp_beauty_resume_begin
.hidden zvp_beauty_resume_begin
zvp_beauty_resume_begin:
    .word 0
.global zvp_beauty_resume_pack76
.hidden zvp_beauty_resume_pack76
zvp_beauty_resume_pack76:
    .word 0
.global zvp_beauty_resume_pin_param
.hidden zvp_beauty_resume_pin_param
zvp_beauty_resume_pin_param:
    .word 0
.global zvp_beauty_resume_thin
.hidden zvp_beauty_resume_thin
zvp_beauty_resume_thin:
    .word 0
.global zvp_beauty_resume_ss_conv
.hidden zvp_beauty_resume_ss_conv
zvp_beauty_resume_ss_conv:
    .word 0
.global zvp_beauty_resume_cmp
.hidden zvp_beauty_resume_cmp
zvp_beauty_resume_cmp:
    .word 0
.global zvp_beauty_resume_layout
.hidden zvp_beauty_resume_layout
zvp_beauty_resume_layout:
    .word 0

.section .note.GNU-stack,"",%progbits
