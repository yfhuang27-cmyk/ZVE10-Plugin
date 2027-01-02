/* ZV-E10 libObj.so + 0xe49750 显示旋转档位折算函数 Thumb 蹦床
 *
 * 原函数（FW 2.02 / 2.03，入口前 16 字节实测）：
 *   e49750: f8 b5        push  {r3, r4, r5, r6, r7, lr}
 *   e49752: 00 af        add   r7, sp, #0
 *   e49754: 3c 7e        ldrb  r4, [r7, #24]      @ arg5 = temp_rot
 *   e49756: 3e 7f        ldrb  r6, [r7, #28]      @ arg6 = disp_orient
 *   e49758: 82 b1        cbz   r2, <e4977c>       @ auto_rot == 0 -> return 0
 *   e4975a: 83 b1        cbz   r3, <e4977e>       @ feasible == 0 -> return a
 *   e4975c: 08 18        adds  r0, r1, r0
 *   e4975e: c5 b2        uxtb  r5, r0
 *
 * 内联 Hook 会覆写前 12 字节，所以这里必须**逐条复现**这 12 字节再跳回 +12。
 * 注意 e49758 / e4975a 是 PC 相对的 cbz：把它们原样搬到别处会指错目标，
 * 因此两个提前返回分支在这里直接展开（语义等价，且都是最终 pop）：
 *   auto_rot == 0  -> r0 = 0
 *   feasible == 0  -> r0 保持入参 a 不变
 * 栈帧（push 6 个寄存器 + add r7,sp,#0）与原函数完全一致，
 * 所以跳回 +12 后原函数的 `pop {r3,r4,r5,r6,r7,pc}` 仍然平衡。
 */
.syntax unified
.thumb
.section .text

.balign 4
.global zvp_pbf_e49750_tramp
.hidden zvp_pbf_e49750_tramp
.type zvp_pbf_e49750_tramp, %function
.thumb_func
zvp_pbf_e49750_tramp:
    push    {r3, r4, r5, r6, r7, lr}
    add     r7, sp, #0
    ldrb    r4, [r7, #24]
    ldrb    r6, [r7, #28]
    cbz     r2, 1f
    cbz     r3, 2f
    /* 继续执行原函数 +12：地址由安装器在运行期写入 resume 槽 */
    ldr     r12, 3f
    ldr     r12, [r12]
    bx      r12
1:  movs    r0, #0
2:  pop     {r3, r4, r5, r6, r7, pc}

.balign 4
3:  .word   zvp_pbf_e49750_resume

.balign 4
.global zvp_pbf_e49750_resume
.hidden zvp_pbf_e49750_resume
zvp_pbf_e49750_resume:
    .word 0

/* ============================================================================
 * viewUnified2.so + 0x008be3e4 (PAS_IndexFooter::setClipName) Thumb 蹦床
 *
 * 原函数入口前 12 字节（FW 2.02 / 2.03 实测）：
 *   8be3e4: f0 b5        push  {r4, r5, r6, r7, lr}
 *   8be3e6: 05 46        mov   r5, r0
 *   8be3e8: 89 b0        sub   sp, #0x24
 *   8be3ea: 00 f5 30 60  add.w r0, r0, #0xb00
 *   8be3ee: 0e 46        mov   r6, r1
 * 零 PC 相对指令，恰好 12 字节指令边界。
 */
.balign 4
.global zvp_idx_clip_tramp
.hidden zvp_idx_clip_tramp
.type zvp_idx_clip_tramp, %function
.thumb_func
zvp_idx_clip_tramp:
    push    {r4, r5, r6, r7, lr}
    mov     r5, r0
    sub     sp, #0x24
    add.w   r0, r0, #0xb00
    mov     r6, r1
    ldr     r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_idx_clip_resume

.balign 4
.global zvp_idx_clip_resume
.hidden zvp_idx_clip_resume
zvp_idx_clip_resume:
    .word 0

/* ============================================================================
 * viewUnified2.so + 0x008be6e8 (PAS_IndexFooter::setDcfDirFile) Thumb 蹦床
 *
 * 原函数入口前 12 字节（FW 2.02 / 2.03 实测）：
 *   8be6e8: 2d e9 f0 41  push.w {r4, r5, r6, r7, r8, lr}
 *   8be6ec: 06 46        mov    r6, r0
 *   8be6ee: 8c b0        sub    sp, #0x30
 *   8be6f0: 00 f5 30 60  add.w  r0, r0, #0xb00
 * 零 PC 相对指令，恰好 12 字节指令边界。
 */
.balign 4
.global zvp_idx_dcf_tramp
.hidden zvp_idx_dcf_tramp
.type zvp_idx_dcf_tramp, %function
.thumb_func
zvp_idx_dcf_tramp:
    push.w  {r4, r5, r6, r7, r8, lr}
    mov     r6, r0
    sub     sp, #0x30
    add.w   r0, r0, #0xb00
    ldr     r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_idx_dcf_resume

.balign 4
.global zvp_idx_dcf_resume
.hidden zvp_idx_dcf_resume
zvp_idx_dcf_resume:
    .word 0

/* ============================================================================
 * viewUnified2.so + 0x008be490 (PAS_IndexFooter::setRawClipName, XAVC S/4K) Thumb 蹦床
 *
 * 原函数入口前 14 字节（FW 2.02 / 2.03 实测）：
 *   8be490: 2d e9 f0 41  push.w {r4, r5, r6, r7, r8, lr}
 *   8be494: 9e b0        sub    sp, #0x78
 *   8be496: 00 af        add    r7, sp, #0
 *   8be498: 04 46        mov    r4, r0
 *   8be49a: 07 f1 54 00  add.w  r0, r7, #0x54
 * 零 PC 相对指令，恰好 14 字节指令边界（前 12 字节覆写分支 + 2 字节 nop）。
 */
.balign 4
.global zvp_idx_raw_tramp
.hidden zvp_idx_raw_tramp
.type zvp_idx_raw_tramp, %function
.thumb_func
zvp_idx_raw_tramp:
    push.w  {r4, r5, r6, r7, r8, lr}
    sub     sp, #0x78
    add     r7, sp, #0
    mov     r4, r0
    add.w   r0, r7, #0x54
    ldr     r12, 1f
    ldr     r12, [r12]
    bx      r12
.balign 4
1:  .word   zvp_idx_raw_resume

.balign 4
.global zvp_idx_raw_resume
.hidden zvp_idx_raw_resume
zvp_idx_raw_resume:
    .word 0
