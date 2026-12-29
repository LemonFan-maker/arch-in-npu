.section .text
.globl mvpu_fast_interp
.type mvpu_fast_interp, @function

// s0=x s2,s3=pc s6=vl s7=rem
// s8,s9=sp ra,gp=a0 a6,a7=a1
// s1,s4,s5=l0_pc s10,s11=l0_sp tp=pref
mvpu_fast_interp:
    addi sp, sp, -64
    sw ra, 60(sp)
    sw gp, 56(sp)
    sw tp, 52(sp)
    sw s0, 48(sp)
    sw s1, 44(sp)
    sw s2, 40(sp)
    sw s3, 36(sp)
    sw s4, 32(sp)
    sw s5, 28(sp)
    sw s6, 24(sp)
    sw s7, 20(sp)
    sw s8, 16(sp)
    sw s9, 12(sp)
    sw s10, 8(sp)
    sw s11, 4(sp)

    lui t0, 0x1964f
    addi t0, t0, -0x400
    sw a1, 52(t0)
    sw a5, 56(t0)
    sw zero, 76(t0)
    sw zero, 80(t0)
    sw zero, 144(t0)

    lui s0, 0x19645
    addi s0, s0, 0x400
    mv s6, a0
    mv s7, a1
    mv s4, a2
    mv s1, a3
    mv s5, a4
    lw s2, 0x200(s0)
    lw s3, 0x204(s0)
    lw s8, 16(s0)
    lw s9, 20(s0)
    lw ra, 80(s0)
    lw gp, 84(s0)
    lw a6, 88(s0)
    lw a7, 92(s0)
    li s10, 0x80
    li s11, 0
    li tp, 0
    j jit_probe_back

fetch_loop:
    beqz s7, exit_done
    sub a0, s2, s1
    sltiu a1, a0, 255
    beqz a1, reload_pc
    bne s3, s5, reload_pc
fetch_hit:
    bltz tp, use_prefetch
    andi a1, a0, 2
    add a0, a0, s4
    bnez a1, fetch_hi16
    lw a2, 0(a0)
    andi a3, a2, 3
    xori a4, a3, 3
    beqz a4, decode_rvi
    srli tp, a2, 16
    not tp, tp
    slli a2, a2, 16
    srli a2, a2, 16
    j decode_rvc

use_prefetch:
    not a2, tp
    li tp, 0
    andi a3, a2, 3
    xori a4, a3, 3
    bnez a4, decode_rvc
    add a0, a0, s4
    j fetch_split

fetch_hi16:
    lhu a2, 0(a0)
    andi a3, a2, 3
    xori a4, a3, 3
    bnez a4, decode_rvc
fetch_split:
    addi t0, s2, 2
    andi a1, t0, 0xff
    beqz a1, fetch_cross_line
    lw a1, 2(a0)
    srli tp, a1, 16
    not tp, tp
    slli a1, a1, 16
    or a2, a2, a1
    j decode_rvi

fetch_cross_line:
    slli t3, t0, 20
    beqz t3, exit_done
    sltu t1, t0, s2
    add t1, s3, t1
    addi t4, t1, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    slli t2, t0, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x1964c
    add t2, t2, t3
    srli t3, t0, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, exit_done
    lw t2, 8(t2)
    lw a1, 0(t2)
    srli tp, a1, 16
    not tp, tp
    slli a1, a1, 16
    or a2, a2, a1
    mv s1, t0
    mv s5, t1
    mv s4, t2
    j decode_rvi

reload_pc:
    li tp, 0
    andi a0, s2, 0xff
    li a1, 0xfe
    bltu a1, a0, exit_done
    andi a1, a0, 1
    bnez a1, exit_done
    lui t0, 0x1964f
    addi t0, t0, -0x400
    li t1, -1
    bne s3, t1, reload_user_pc
    lw t3, 0(t0)
    bltu s2, t3, 1f
    lw t3, 4(t0)
    bgeu t3, s2, exit_done
1:
    lw t3, 108(t0)
    beq t3, s2, exit_done
    lw t3, 112(t0)
    beq t3, s2, exit_done
reload_vl_pc_only:
    slli t1, s2, 15
    srli t1, t1, 23
    slli t1, t1, 4
    lui t2, 0x1964c
    add t1, t1, t2
    andi t3, s2, -256
    srli t4, s2, 17
    slli t4, t4, 17
    lui t2, 0x10
    addi t2, t2, -0x400
    or t4, t4, t2
    or t4, t4, s6
    lw t2, 0(t1)
    bne t2, t4, vl_pc_refill
    lw s4, 8(t1)
    mv s1, t3
    mv s5, s3
    slli t2, s2, 20
    beqz t2, jit_probe_back
    j fetch_hit

reload_user_pc:
    slli t1, s2, 15
    srli t1, t1, 23
    slli t1, t1, 4
    lui t2, 0x1964c
    add t1, t1, t2
    andi t3, s2, -256
    addi t4, s3, 0x40
    srli t2, t4, 7
    bnez t2, vl_pc_refill
    srli t2, s2, 17
    slli t2, t2, 17
    slli t4, t4, 10
    or t4, t4, t2
    or t4, t4, s6
    lw t2, 0(t1)
    bne t2, t4, vl_pc_refill
    lw s4, 8(t1)
    mv s1, t3
    mv s5, s3
    slli t2, s2, 20
    beqz t2, jit_probe_back
    j fetch_hit

vl_pc_refill:
    lw t2, 0x254(s0)
    srli t2, t2, 28
    li t5, 8
    bne t2, t5, exit_done
    addi t2, s3, 0x40
    li t5, 0x80
    bgeu t2, t5, exit_done
    srli t4, s2, 12
    slli t5, s3, 20
    or t4, t4, t5
    srli t5, s3, 12
    srli t2, t4, 9
    xor t2, t4, t2
    srli a1, t4, 18
    xor t2, t2, a1
    slli t2, t2, 23
    srli t2, t2, 19
    lui a1, 0x19679
    add t2, t2, a1
    lw a2, 12(t2)
    andi a3, a2, -256
    lw a4, 60(t0)
    bne a3, a4, vl_pc_c_refill
    andi a3, a2, 9
    li a4, 9
    bne a3, a4, vl_pc_c_refill
    lw a3, 0(t2)
    bne a3, t4, vl_pc_c_refill
    lw a3, 4(t2)
    bne a3, t5, vl_pc_c_refill
    lw a3, 0x27c(s0)
    andi a2, a2, 0x10
    beqz a3, 1f
    bnez a2, exit_done
    j 2f
1:
    beqz a2, exit_done
2:
    lw t4, 8(t2)
    srli t5, s2, 8
    andi t5, t5, 15
    slli t5, t5, 8
    or t4, t4, t5
    lui t5, 0x80000
    sub t4, t4, t5
    lw t5, 64(t0)
    bgeu t4, t5, exit_done
    srli t5, t4, 8
    lw a2, 68(t0)
    and a2, t5, a2
    slli a3, a2, 3
    lui a4, 0x19646
    add a3, a3, a4
    lui a4, 0x80000
    or a4, t5, a4
    lui a5, 0xc0000
    addi a5, a5, -1
    lw t2, 0(a3)
    and t2, t2, a5
    beq t2, a4, 3f
    lw t2, 4(a3)
    and t2, t2, a5
    bne t2, a4, vl_pc_c_refill
    slli a3, a2, 1
    ori a3, a3, 1
    li a4, 0
    j 4f
3:
    slli a3, a2, 1
    li a4, 1
4:
    lui a5, 0x19647
    add a2, a2, a5
    sb a4, 0(a2)
    slli a2, a3, 8
    lui a4, 0x19650
    add a2, a2, a4
    slli a3, a3, 1
    lui a4, 0x1964f
    addi a4, a4, -0x800
    add a3, a3, a4
    lhu a4, 0(a3)
    slli a5, s2, 15
    srli a5, a5, 23
    li t2, 512
    bgeu a4, t2, 5f
    beq a4, a5, 5f
    slli a4, a4, 4
    lui t2, 0x1964c
    add a4, a4, t2
    lw t2, 8(a4)
    bne t2, a2, 5f
    sw zero, 0(a4)
5:
    sh a5, 0(a3)
    srli t5, s2, 17
    slli t5, t5, 17
    addi t2, s3, 0x40
    slli t2, t2, 10
    or t5, t5, t2
    or t5, t5, s6
    sw t5, 0(t1)
    sw a2, 8(t1)
    sw t4, 12(t1)
    lw t2, 76(t0)
    addi t2, t2, 1
    sw t2, 76(t0)
    mv s4, a2
    mv s1, t3
    mv s5, s3
    j jit_probe_back

vl_pc_c_refill:
    addi sp, sp, -16
    sw ra, 0(sp)
    sw gp, 4(sp)
    sw a6, 8(sp)
    sw a7, 12(sp)
    lw a0, 116(t0)
    mv a1, s2
    mv a2, s3
    li a3, 3
    lw t2, 120(t0)
    jalr ra, t2
    lw ra, 0(sp)
    lw gp, 4(sp)
    lw a6, 8(sp)
    lw a7, 12(sp)
    addi sp, sp, 16
    lui t0, 0x1964f
    addi t0, t0, -0x400
    lw s6, 124(t0)
    li s10, 0x80
    lui s5, 0xdead
    beqz a0, exit_done
    mv s4, a0
    andi s1, s2, -256
    mv s5, s3

jit_probe_back:
    beqz s7, exit_done
    li t3, 48
    bltu s7, t3, fetch_loop
    lui t0, 0x1964f
    addi t0, t0, -0x400
    li t1, -1
    bne s3, t1, jit_probe_back_user
    lw t3, 8(t0)
    bgeu s2, t3, fetch_loop
    lui t3, 0x80001
    bltu s2, t3, fetch_loop
    mv t4, s2
jit_probe_tbl:
    srli t1, t4, 1
    srli t2, t4, 12
    xor t1, t1, t2
    slli t1, t1, 21
    srli t1, t1, 17
    lui t2, 0x19670
    add t1, t1, t2
    lw t2, 0(t1)
    bne t2, t4, 1f
    lw a2, 4(t1)
    bnez a2, hit_jit_call
    j fetch_loop
1:
    lw t2, 8(t1)
    bne t2, t4, 2f
    lw a2, 12(t1)
    bnez a2, hit_jit_call
    j fetch_loop
2:
    srli t2, s7, 3
    xor t2, t2, s7
    andi t2, t2, 7
    bnez t2, fetch_loop
    lw t2, 80(t0)
    beq t2, t4, fetch_loop
    sw t4, 80(t0)
    lw t2, 28(t0)
    li t3, 224
    bgeu t2, t3, fetch_loop
    slli t3, t2, 2
    addi t5, t0, 0x100
    add t5, t5, t3
    sw t4, 0(t5)
    addi t2, t2, 1
    sw t2, 28(t0)
    j fetch_loop
jit_probe_back_user:
    lw t2, 12(t0)
    beqz t2, fetch_loop
    andi t3, s2, 1
    bnez t3, fetch_loop
    addi t4, s3, 0x40
    srli t2, t4, 7
    bnez t2, fetch_loop
    slli t1, s2, 15
    srli t1, t1, 23
    slli t1, t1, 4
    lui t2, 0x1964c
    add t1, t1, t2
    srli t3, s2, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t2, 0(t1)
    bne t2, t4, fetch_loop
    lw t4, 12(t1)
    andi t2, s2, 0xff
    or t4, t4, t2
    beqz t4, fetch_loop
    j jit_probe_tbl

hit_jit_call:
    srli a0, a2, 17
    li a1, 33
    bltu a0, a1, hit_jit_tramp
    addi a1, t0, 0x600
    add a1, a1, a0
    lbu a3, 0(a1)
    bnez a3, hit_jit_tramp
    lui a1, 0x19650
    lw a3, -0xe0(a1)
    li a0, 103
    bltu a3, a0, hit_jit_tramp
    lw a3, -0xdc(a1)
    addi a3, a3, 1
    sw a3, -0xdc(a1)
    andi a0, s7, 15
    bnez a0, fetch_loop
    j 4f
hit_jit_tramp:
    sw s2, 0x200(s0)
    sw s3, 0x204(s0)
    addi sp, sp, -16
    sw s7, 0(sp)
    sw s5, 4(sp)
    sw s1, 8(sp)
    sw s4, 12(sp)
    lui tp, 0xf
    addi tp, tp, -0x600
    mv s1, s8
    mv s2, s9
    mv s3, s6
    mv s4, s7
    mv s6, ra
    mv s7, gp
    mv s8, a6
    mv s9, a7
    mv gp, t4
    li s5, 0
    lw t2, 44(t0)
    jalr ra, t2
    mv t5, s5
    slli a0, s5, 1
    srli a0, a0, 1
    mv t4, gp
    mv ra, s6
    mv gp, s7
    mv a6, s8
    mv a7, s9
    mv s8, s1
    mv s9, s2
    mv s6, s3
    lw s7, 0(sp)
    lw s5, 4(sp)
    lw s1, 8(sp)
    lw s4, 12(sp)
    addi sp, sp, 16
    lw s2, 0x200(s0)
    lw s3, 0x204(s0)
    lui t0, 0x1964f
    addi t0, t0, -0x400
    lw t2, 144(t0)
    bnez t2, hit_jit_miss
    bnez a0, 7f
    li tp, 0
    andi t2, s7, 15
    beqz t2, 4f
    j fetch_loop
7:
    lw t1, 32(t0)
    addi t1, t1, 1
    sw t1, 32(t0)
    lw t2, 36(t0)
    add t2, t2, a0
    sw t2, 36(t0)
    andi t2, t1, 31
    beqz t2, 4f
    andi t2, t1, 1
    beqz t2, 2f
    bltz t5, 2f
    bgeu a0, s7, 2f
    sub t3, s7, a0
    li t2, 48
    bltu t3, t2, 2f
    li t2, -1
    bne s3, t2, 5f
    lw t3, 8(t0)
    bgeu s2, t3, 2f
    lui t3, 0x80001
    bltu s2, t3, 2f
    mv t4, s2
    j 6f
5:
    lw t2, 12(t0)
    beqz t2, 2f
    addi t3, s3, 0x40
    srli t1, t3, 7
    bnez t1, 2f
    srli t1, s2, 8
    andi t1, t1, 0x1ff
    slli t1, t1, 4
    lui t5, 0x1964c
    add t1, t1, t5
    srli t5, s2, 17
    slli t5, t5, 17
    slli t3, t3, 10
    or t3, t3, t5
    or t3, t3, s6
    lw t5, 0(t1)
    bne t5, t3, 2f
    lw t4, 12(t1)
    andi t3, s2, 0xff
    or t4, t4, t3
    beqz t4, 2f
6:
    lw t2, 80(t0)
    beq t2, t4, 2f
    sw t4, 80(t0)
    lw t2, 28(t0)
    li t3, 224
    bgeu t2, t3, 2f
    slli t3, t2, 2
    addi t5, t0, 0x100
    add t5, t5, t3
    sw t4, 0(t5)
    addi t2, t2, 1
    sw t2, 28(t0)
    j 2f
4:
    lw t2, 28(t0)
    li t3, 256
    bgeu t2, t3, 2f
    ori t4, t4, 1
    slli t3, t2, 2
    addi t5, t0, 0x100
    add t5, t5, t3
    sw t4, 0(t5)
    addi t2, t2, 1
    sw t2, 28(t0)
2:
    beqz a0, fetch_loop
    lui s5, 0xdead
    li s10, 0x80
    li tp, 0
    bgeu a0, s7, 3f
    sub s7, s7, a0
    lw t2, 0x27c(s0)
    lw t3, 12(t0)
    beq t2, t3, exit_done
    j fetch_loop
hit_jit_miss:
    beqz a0, exit_done
    lw t1, 32(t0)
    addi t1, t1, 1
    sw t1, 32(t0)
    lw t2, 36(t0)
    add t2, t2, a0
    sw t2, 36(t0)
    bgeu a0, s7, 3f
    sub s7, s7, a0
    j exit_done
3:
    li s7, 0
    j exit_done

decode_rvc:
    srli a4, a2, 13
    li a5, 2
    beq a3, a5, rvc_q2
    bnez a3, rvc_q1

rvc_q0:
    srli a0, a2, 2
    andi a0, a0, 7
    addi a0, a0, 8
    srli a1, a2, 7
    andi a1, a1, 7
    addi a1, a1, 8
    andi a5, a4, 1
    bnez a5, rvc_mem64
    li a5, 2
    beq a4, a5, rvc_lw
    li a5, 6
    beq a4, a5, rvc_sw
    bnez a4, exit_done

    srli t0, a2, 4
    andi t0, t0, 4
    srli t1, a2, 2
    andi t1, t1, 8
    or t0, t0, t1
    srli t1, a2, 7
    andi t1, t1, 0x30
    or t0, t0, t1
    srli t1, a2, 1
    andi t1, t1, 0x3c0
    or t0, t0, t1
    beqz t0, exit_done
    add t1, s8, t0
    sltu t2, t1, s8
    add t2, s9, t2
    li t3, 10
    beq a0, t3, 1f
    li t3, 11
    beq a0, t3, 2f
    slli a0, a0, 3
    add a0, s0, a0
    sw t1, 0(a0)
    sw t2, 4(a0)
    j next_pc2
1:
    mv ra, t1
    mv gp, t2
    j next_pc2
2:
    mv a6, t1
    mv a7, t2
    j next_pc2

rvc_mem64:
    srli t0, a2, 7
    andi t0, t0, 0x38
    slli t1, a2, 1
    andi t1, t1, 0xc0
    or t0, t0, t1
    li t3, 10
    beq a1, t3, 1f
    li t3, 11
    beq a1, t3, 3f
    slli a1, a1, 3
    add a1, s0, a1
    lw t1, 0(a1)
    lw t2, 4(a1)
    j 2f
1:
    mv t1, ra
    mv t2, gp
    j 2f
3:
    mv t1, a6
    mv t2, a7
2:
    add a3, t1, t0
    sltu t3, a3, t1
    add a5, t2, t3
    andi t0, a4, 2
    beqz t0, rvc_fp_mem64
    andi a4, a4, 4
    bnez a4, rvc_sd
    mv t5, a0
    j fast_ld64_rvc

rvc_sd:
    li t3, 10
    beq a0, t3, 3f
    li t3, 11
    beq a0, t3, 5f
    slli a0, a0, 3
    add a0, s0, a0
    lw t0, 0(a0)
    lw t1, 4(a0)
    j fast_sd64_rvc
3:
    mv t0, ra
    mv t1, gp
    j fast_sd64_rvc
5:
    mv t0, a6
    mv t1, a7
    j fast_sd64_rvc

rvc_lw:
    srli t0, a2, 4
    andi t0, t0, 4
    srli t1, a2, 7
    andi t1, t1, 0x38
    or t0, t0, t1
    srli t1, a2, 5
    andi t1, t1, 1
    slli t1, t1, 6
    or t0, t0, t1
    li t3, 10
    beq a1, t3, 1f
    li t3, 11
    beq a1, t3, 3f
    slli a1, a1, 3
    add a1, s0, a1
    lw t1, 0(a1)
    lw t2, 4(a1)
    j 2f
1:
    mv t1, ra
    mv t2, gp
    j 2f
3:
    mv t1, a6
    mv t2, a7
2:
    add a3, t1, t0
    sltu t3, a3, t1
    add a5, t2, t3
    mv t5, a0
    j fast_lw_rvc

rvc_sw:
    srli t0, a2, 4
    andi t0, t0, 4
    srli t1, a2, 7
    andi t1, t1, 0x38
    or t0, t0, t1
    srli t1, a2, 5
    andi t1, t1, 1
    slli t1, t1, 6
    or t0, t0, t1
    li t3, 10
    beq a1, t3, 1f
    li t3, 11
    beq a1, t3, 4f
    slli a1, a1, 3
    add a1, s0, a1
    lw t1, 0(a1)
    lw t2, 4(a1)
    j 2f
1:
    mv t1, ra
    mv t2, gp
    j 2f
4:
    mv t1, a6
    mv t2, a7
2:
    add a3, t1, t0
    sltu t3, a3, t1
    add a5, t2, t3
    li t3, 10
    beq a0, t3, 3f
    li t3, 11
    beq a0, t3, 5f
    slli a0, a0, 3
    add a0, s0, a0
    lw t0, 0(a0)
    j fast_sw_rvc
3:
    mv t0, ra
    j fast_sw_rvc
5:
    mv t0, a6
    j fast_sw_rvc

rvc_q2:
    srli a0, a2, 7
    andi a0, a0, 31
    srli a1, a2, 2
    andi a1, a1, 31
    li a5, 4
    beq a4, a5, rvc_q2_f4
    li a5, 7
    beq a4, a5, rvc_sdsp
    li a5, 3
    beq a4, a5, rvc_ldsp
    beqz a4, rvc_slli
    li a5, 6
    beq a4, a5, rvc_swsp
    li a5, 2
    beq a4, a5, rvc_lwsp
    li a5, 1
    beq a4, a5, rvc_ldsp
    j rvc_sdsp

rvc_q2_f4:
    srli t0, a2, 12
    andi t0, t0, 1
    bnez t0, rvc_q2_f4_hi
    beqz a1, rvc_jr
    beqz a0, next_pc2
    li t2, 10
    beq a1, t2, 2f
    li t2, 11
    beq a1, t2, 3f
    li t2, 2
    beq a1, t2, 1f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    lw t1, 4(a1)
    j wr_rd_pc2
1:
    mv t0, s8
    mv t1, s9
    j wr_rd_pc2
2:
    mv t0, ra
    mv t1, gp
    j wr_rd_pc2
3:
    mv t0, a6
    mv t1, a7
    j wr_rd_pc2

rvc_jr:
    beqz a0, exit_done
    addi t2, a0, -1
    beqz t2, 5f
    li t2, 10
    beq a0, t2, 2f
    li t2, 11
    beq a0, t2, 4f
    li t2, 2
    beq a0, t2, 1f
    slli a0, a0, 3
    add a0, s0, a0
    lw s2, 0(a0)
    lw s3, 4(a0)
    j 3f
1:
    mv s2, s8
    mv s3, s9
    j 3f
2:
    mv s2, ra
    mv s3, gp
    j 3f
4:
    mv s2, a6
    mv s3, a7
    j 3f
5:
    lw s2, 8(s0)
    lw s3, 12(s0)
3:
    andi s2, s2, -2
    li tp, 0
    addi s7, s7, -1
    j jit_probe_back

rvc_q2_f4_hi:
    beqz a1, rvc_jalr
    beqz a0, next_pc2
    li t5, 10
    beq a0, t5, 1f
    li t5, 11
    beq a0, t5, 7f
    li t5, 2
    beq a0, t5, 2f
    slli t2, a0, 3
    add t2, s0, t2
    lw t0, 0(t2)
    lw t1, 4(t2)
    j 3f
1:
    mv t0, ra
    mv t1, gp
    j 3f
7:
    mv t0, a6
    mv t1, a7
    j 3f
2:
    mv t0, s8
    mv t1, s9
3:
    li t5, 10
    beq a1, t5, 4f
    li t5, 11
    beq a1, t5, 8f
    li t5, 2
    beq a1, t5, 5f
    slli a1, a1, 3
    add a1, s0, a1
    lw t3, 0(a1)
    lw t4, 4(a1)
    j 6f
4:
    mv t3, ra
    mv t4, gp
    j 6f
8:
    mv t3, a6
    mv t4, a7
    j 6f
5:
    mv t3, s8
    mv t4, s9
6:
    add a3, t0, t3
    sltu a4, a3, t0
    add t1, t1, t4
    add t1, t1, a4
    mv t0, a3
    j wr_rd_pc2

rvc_jalr:
    beqz a0, exit_done
    li t2, 10
    beq a0, t2, 2f
    li t2, 11
    beq a0, t2, 4f
    li t2, 2
    beq a0, t2, 1f
    slli a0, a0, 3
    add a0, s0, a0
    lw t0, 0(a0)
    lw t1, 4(a0)
    j 3f
1:
    mv t0, s8
    mv t1, s9
    j 3f
2:
    mv t0, ra
    mv t1, gp
    j 3f
4:
    mv t0, a6
    mv t1, a7
3:
    addi t2, s2, 2
    sltu t3, t2, s2
    add t3, s3, t3
    sw t2, 8(s0)
    sw t3, 12(s0)
    andi s2, t0, -2
    mv s3, t1
    li tp, 0
    addi s7, s7, -1
    j jit_probe_back

rvc_sdsp:
    srli t0, a2, 7
    andi t0, t0, 0x38
    srli t1, a2, 1
    andi t1, t1, 0x1c0
    or t0, t0, t1
    add a3, s8, t0
    sltu t2, a3, s8
    add a5, s9, t2
    andi t0, a4, 2
    beqz t0, rvc_fsdsp
    beqz a1, 1f
    li t2, 10
    beq a1, t2, 3f
    li t2, 11
    beq a1, t2, 5f
    li t2, 2
    beq a1, t2, 4f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    lw t1, 4(a1)
    j fast_sd64_rvc
1:
    li t0, 0
    li t1, 0
    j fast_sd64_rvc
3:
    mv t0, ra
    mv t1, gp
    j fast_sd64_rvc
5:
    mv t0, a6
    mv t1, a7
    j fast_sd64_rvc
4:
    mv t0, s8
    mv t1, s9
    j fast_sd64_rvc

rvc_ldsp:
    srli t0, a2, 2
    andi t0, t0, 0x18
    srli t1, a2, 7
    andi t1, t1, 0x20
    or t0, t0, t1
    srli t1, a2, 2
    andi t1, t1, 7
    slli t1, t1, 6
    or t0, t0, t1
    add a3, s8, t0
    sltu t2, a3, s8
    add a5, s9, t2
    andi t0, a4, 2
    beqz t0, rvc_fp_mem64
    mv t5, a0
    j fast_ld64_rvc

rvc_swsp:
    srli t0, a2, 7
    andi t0, t0, 0x3c
    srli t1, a2, 1
    andi t1, t1, 0xc0
    or t0, t0, t1
    add a3, s8, t0
    sltu t2, a3, s8
    add a5, s9, t2
    andi t0, a4, 2
    beqz t0, rvc_fsdsp
    beqz a1, 1f
    li t2, 10
    beq a1, t2, 3f
    li t2, 11
    beq a1, t2, 5f
    li t2, 2
    beq a1, t2, 4f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    j fast_sw_rvc
1:
    li t0, 0
    j fast_sw_rvc
3:
    mv t0, ra
    j fast_sw_rvc
5:
    mv t0, a6
    j fast_sw_rvc
4:
    mv t0, s8
    j fast_sw_rvc

rvc_lwsp:
    srli t0, a2, 2
    andi t0, t0, 0x1c
    srli t1, a2, 7
    andi t1, t1, 0x20
    or t0, t0, t1
    srli t1, a2, 2
    andi t1, t1, 3
    slli t1, t1, 6
    or t0, t0, t1
    add a3, s8, t0
    sltu t2, a3, s8
    add a5, s9, t2
    mv t5, a0
    j fast_lw_rvc

rvc_slli:
    beqz a0, next_pc2
    srli t2, a2, 7
    andi t2, t2, 0x20
    or t2, t2, a1
    beqz t2, next_pc2
    li t4, 10
    beq a0, t4, 2f
    li t4, 11
    beq a0, t4, 5f
    li t4, 2
    beq a0, t4, 3f
    slli t3, a0, 3
    add t3, s0, t3
    lw t0, 0(t3)
    li t4, 32
    bgeu t2, t4, 1f
    lw t1, 4(t3)
    j 4f
2:
    mv t0, ra
    mv t1, gp
    j 4f
5:
    mv t0, a6
    mv t1, a7
    j 4f
3:
    mv t0, s8
    mv t1, s9
4:
    li t4, 32
    bgeu t2, t4, 1f
    sub t4, t4, t2
    sll t1, t1, t2
    srl t3, t0, t4
    or t1, t1, t3
    sll t0, t0, t2
    j wr_rd_pc2
1:
    sll t1, t0, t2
    li t0, 0
    j wr_rd_pc2

rvc_q1:
    srli a0, a2, 7
    andi a0, a0, 31
    beqz a4, rvc_addi
    li a5, 4
    beq a4, a5, rvc_q1_imm
    li a5, 6
    beq a4, a5, rvc_beqz
    li a5, 2
    beq a4, a5, rvc_li
    li a5, 7
    beq a4, a5, rvc_bnez
    li a5, 5
    beq a4, a5, rvc_j

rvc_q1_imm:
    srli a1, a2, 2
    andi a1, a1, 31
    srli t0, a2, 7
    andi t0, t0, 0x20
    or a1, a1, t0
    slli t6, a1, 26
    srai t6, t6, 26
    li a5, 4
    beq a4, a5, rvc_q1_f4
    li a5, 3
    beq a4, a5, rvc_q1_f3
    beqz a0, next_pc2
    li t2, 10
    beq a0, t2, 1f
    li t2, 11
    beq a0, t2, 3f
    li t2, 2
    beq a0, t2, 2f
    slli t2, a0, 3
    add t2, s0, t2
    lw t0, 0(t2)
    add t0, t0, t6
    srai t1, t0, 31
    sw t0, 0(t2)
    sw t1, 4(t2)
    j next_pc2
1:
    add ra, ra, t6
    srai gp, ra, 31
    j next_pc2
3:
    add a6, a6, t6
    srai a7, a6, 31
    j next_pc2
2:
    add s8, s8, t6
    srai s9, s8, 31
    j next_pc2

rvc_addi:
    beqz a0, next_pc2
    srli t0, a2, 2
    andi t0, t0, 31
    slli t6, a2, 19
    srai t6, t6, 31
    andi t6, t6, -32
    or t6, t6, t0
    beqz t6, next_pc2
    li t2, 10
    beq a0, t2, rvc_addi_a0
    li t2, 11
    beq a0, t2, rvc_addi_a1
    li t2, 2
    beq a0, t2, rvc_addi_sp
    slli t2, a0, 3
    add t2, s0, t2
    lw t0, 0(t2)
    lw t1, 4(t2)
    add t3, t0, t6
    sltu t4, t3, t0
    srai t5, t6, 31
    add t1, t1, t5
    add t1, t1, t4
    sw t3, 0(t2)
    sw t1, 4(t2)
    j next_pc2
rvc_addi_a0:
    add t3, ra, t6
    sltu t4, t3, ra
    srai t5, t6, 31
    mv ra, t3
    add gp, gp, t5
    add gp, gp, t4
    j next_pc2
rvc_addi_a1:
    add t3, a6, t6
    sltu t4, t3, a6
    srai t5, t6, 31
    mv a6, t3
    add a7, a7, t5
    add a7, a7, t4
    j next_pc2
rvc_addi_sp:
    add t3, s8, t6
    sltu t4, t3, s8
    srai t5, t6, 31
    mv s8, t3
    add s9, s9, t5
    add s9, s9, t4
    j next_pc2

rvc_li:
    beqz a0, next_pc2
    srli t0, a2, 2
    andi t0, t0, 31
    slli t1, a2, 19
    srai t1, t1, 31
    andi t3, t1, -32
    or t0, t0, t3
    j wr_rd_pc2

rvc_q1_f3:
    li a5, 2
    beq a0, a5, rvc_addi16sp
    beqz a1, exit_done
    beqz a0, next_pc2
    slli t0, t6, 12
    srai t1, t0, 31
    j wr_rd_pc2

rvc_addi16sp:
    srli t0, a2, 2
    andi t0, t0, 0x10
    slli t1, a2, 3
    andi t1, t1, 0x20
    or t0, t0, t1
    srli t1, a2, 5
    andi t1, t1, 1
    slli t1, t1, 6
    or t0, t0, t1
    srli t1, a2, 3
    andi t1, t1, 3
    slli t1, t1, 7
    or t0, t0, t1
    srli t1, a2, 12
    andi t1, t1, 1
    slli t1, t1, 9
    or t0, t0, t1
    beqz t0, exit_done
    slli t0, t0, 22
    srai t0, t0, 22
    add t1, s8, t0
    sltu t2, t1, s8
    srai t3, t0, 31
    mv s8, t1
    add s9, s9, t3
    add s9, s9, t2
    j next_pc2

rvc_q1_f4:
    andi a0, a0, 7
    addi a0, a0, 8
    li t4, 10
    beq a0, t4, 1f
    li t4, 11
    beq a0, t4, 6f
    slli t2, a0, 3
    add t2, s0, t2
    lw t0, 0(t2)
    lw t1, 4(t2)
    j 2f
1:
    mv t0, ra
    mv t1, gp
    j 2f
6:
    mv t0, a6
    mv t1, a7
2:
    srli t3, a2, 10
    andi t3, t3, 3
    beqz t3, rvc_srli
    li a5, 1
    beq t3, a5, rvc_srai
    li a5, 2
    beq t3, a5, rvc_andi
    srli a3, a2, 2
    andi a3, a3, 7
    addi a3, a3, 8
    li t4, 10
    beq a3, t4, 3f
    li t4, 11
    beq a3, t4, 7f
    slli a3, a3, 3
    add a3, s0, a3
    lw t3, 0(a3)
    lw t4, 4(a3)
    j 4f
3:
    mv t3, ra
    mv t4, gp
    j 4f
7:
    mv t3, a6
    mv t4, a7
4:
    srli a4, a2, 5
    andi a4, a4, 3
    srli a5, a2, 12
    andi a5, a5, 1
    bnez a5, rvc_q1_f4_w
    beqz a4, rvc_sub
    li a5, 1
    beq a4, a5, rvc_xor
    li a5, 2
    beq a4, a5, rvc_or
    and t0, t0, t3
    and t1, t1, t4
    j wr_rd_pc2
rvc_sub:
    sltu a5, t0, t3
    sub t0, t0, t3
    sub t1, t1, t4
    sub t1, t1, a5
    j wr_rd_pc2
rvc_xor:
    xor t0, t0, t3
    xor t1, t1, t4
    j wr_rd_pc2
rvc_or:
    or t0, t0, t3
    or t1, t1, t4
    j wr_rd_pc2
rvc_q1_f4_w:
    beqz a4, 5f
    li a5, 1
    bne a4, a5, exit_done
    add t0, t0, t3
    srai t1, t0, 31
    j wr_rd_pc2
5:
    sub t0, t0, t3
    srai t1, t0, 31
    j wr_rd_pc2

rvc_srli:
    beqz a1, next_pc2
    li t4, 32
    bgeu a1, t4, 1f
    sub t4, t4, a1
    srl t0, t0, a1
    sll t3, t1, t4
    or t0, t0, t3
    srl t1, t1, a1
    j wr_rd_pc2
1:
    srl t0, t1, a1
    li t1, 0
    j wr_rd_pc2

rvc_srai:
    beqz a1, next_pc2
    li t4, 32
    bgeu a1, t4, 1f
    sub t4, t4, a1
    srl t0, t0, a1
    sll t3, t1, t4
    or t0, t0, t3
    sra t1, t1, a1
    j wr_rd_pc2
1:
    sra t0, t1, a1
    srai t1, t1, 31
    j wr_rd_pc2

rvc_andi:
    and t0, t0, t6
    srai t3, t6, 31
    and t1, t1, t3
    j wr_rd_pc2

rvc_beqz:
    andi a0, a0, 7
    addi a0, a0, 8
    li t2, 10
    beq a0, t2, 1f
    li t2, 11
    beq a0, t2, 2f
    slli a0, a0, 3
    add a0, s0, a0
    lw t0, 0(a0)
    bnez t0, next_pc2
    lw t1, 4(a0)
    bnez t1, next_pc2
    j rvc_cb_take
1:
    or t0, ra, gp
    bnez t0, next_pc2
    j rvc_cb_take
2:
    or t0, a6, a7
    bnez t0, next_pc2
    j rvc_cb_take

rvc_bnez:
    andi a0, a0, 7
    addi a0, a0, 8
    li t2, 10
    beq a0, t2, 1f
    li t2, 11
    beq a0, t2, 2f
    slli a0, a0, 3
    add a0, s0, a0
    lw t0, 0(a0)
    bnez t0, rvc_cb_take
    lw t1, 4(a0)
    beqz t1, next_pc2
    j rvc_cb_take
1:
    or t0, ra, gp
    beqz t0, next_pc2
    j rvc_cb_take
2:
    or t0, a6, a7
    beqz t0, next_pc2

rvc_cb_take:
    srli t0, a2, 2
    andi t0, t0, 6
    srli t1, a2, 7
    andi t1, t1, 0x18
    or t0, t0, t1
    slli t1, a2, 3
    andi t1, t1, 0x20
    or t0, t0, t1
    slli t1, a2, 1
    andi t1, t1, 0xc0
    or t0, t0, t1
    slli t3, a2, 19
    srai t3, t3, 31
    slli t1, t3, 8
    or t0, t0, t1
    add t1, s2, t0
    sltu t2, t1, s2
    mv s2, t1
    add s3, s3, t3
    add s3, s3, t2
    li tp, 0
    addi s7, s7, -1
    j jit_probe_back

rvc_j:
    srli t0, a2, 2
    andi t0, t0, 0xe
    srli t1, a2, 7
    andi t1, t1, 0x10
    or t0, t0, t1
    slli t1, a2, 3
    andi t1, t1, 0x20
    or t0, t0, t1
    srli t1, a2, 1
    andi t1, t1, 0x340
    or t0, t0, t1
    slli t1, a2, 1
    andi t1, t1, 0x80
    or t0, t0, t1
    slli t1, a2, 2
    andi t1, t1, 0x400
    or t0, t0, t1
    slli t3, a2, 19
    srai t3, t3, 31
    slli t1, t3, 11
    or t0, t0, t1
    add t1, s2, t0
    sltu t2, t1, s2
    mv s2, t1
    add s3, s3, t3
    add s3, s3, t2
    li tp, 0
    addi s7, s7, -1
    j jit_probe_back

vl_dr_refill:
    lui t0, 0x1964f
    addi t0, t0, -0x400
    lw t3, 0x254(s0)
    srli t3, t3, 28
    li t4, 8
    bne t3, t4, exit_done
    addi t3, a5, 0x40
    li t4, 0x80
    bgeu t3, t4, exit_done
    srli t1, a3, 12
    slli t3, a5, 20
    or t1, t1, t3
    srli t3, a5, 12
    srli t4, t1, 9
    xor t4, t1, t4
    srli a1, t1, 18
    xor t4, t4, a1
    slli t4, t4, 23
    srli t4, t4, 19
    lui a1, 0x19679
    add t4, t4, a1
    lw a1, 12(t4)
    andi a2, a1, -256
    lw s10, 60(t0)
    bne a2, s10, vl_dr_c_refill
    andi a2, a1, 3
    li s10, 3
    bne a2, s10, vl_dr_c_refill
    lw a2, 0(t4)
    bne a2, t1, vl_dr_c_refill
    lw a2, 4(t4)
    bne a2, t3, vl_dr_c_refill
    lw a2, 0x27c(s0)
    andi a1, a1, 0x10
    beqz a2, 1f
    bnez a1, vl_dr_c_refill
    j 2f
1:
    beqz a1, exit_done
2:
    lw t1, 8(t4)
    srli t3, a3, 8
    andi t3, t3, 15
    slli t3, t3, 8
    or t1, t1, t3
    lui t3, 0x80000
    sub t1, t1, t3
    lw t3, 64(t0)
    bgeu t1, t3, exit_done
    lw t3, 40(t0)
    bnez t3, vl_dr_refill_smp
    srli t3, t1, 8
    lw a1, 68(t0)
    and a1, t3, a1
    slli a2, a1, 3
    lui s10, 0x19646
    add a2, a2, s10
    lui s10, 0x80000
    or s10, t3, s10
    lui s11, 0xc0000
    addi s11, s11, -1
    lw t4, 0(a2)
    and t4, t4, s11
    beq t4, s10, 3f
    lw t4, 4(a2)
    and t4, t4, s11
    bne t4, s10, vl_dr_c_refill
    slli a2, a1, 1
    ori a2, a2, 1
    li s10, 0
    j 4f
3:
    slli a2, a1, 1
    li s10, 1
4:
    lui s11, 0x19647
    add a1, a1, s11
    sb s10, 0(a1)
    slli a1, a2, 8
    lui s10, 0x19650
    add a1, a1, s10
    slli a2, a2, 1
    lui s10, 0x1964e
    add a2, a2, s10
    lhu s10, 0(a2)
    slli s11, a3, 15
    srli s11, s11, 23
    li t4, 512
    bgeu s10, t4, 5f
    beq s10, s11, 5f
    slli s10, s10, 4
    lui t4, 0x19648
    add s10, s10, t4
    lw t4, 8(s10)
    bne t4, a1, 5f
    sw zero, 0(s10)
5:
    sh s11, 0(a2)
    j .Ldr_install

vl_dr_refill_smp:
    srli a1, t1, 8
    andi a1, a1, 127
    slli a2, a1, 3
    lui s10, 0x19678
    add a2, a2, s10
    lw s10, 72(t0)
    or s10, t1, s10
    lw t4, 0(a2)
    andi t4, t4, -2
    beq t4, s10, 1f
    lw t4, 4(a2)
    andi t4, t4, -2
    bne t4, s10, vl_dr_c_refill
    slli a2, a1, 1
    ori a2, a2, 1
    li s10, 0
    j 2f
1:
    slli a2, a1, 1
    li s10, 1
2:
    lui s11, 0x19679
    addi s11, s11, -0x800
    add a1, a1, s11
    sb s10, 0(a1)
    slli a1, a2, 8
    lui s10, 0x19660
    add a1, a1, s10
    slli a2, a2, 1
    lui s10, 0x19678
    addi s10, s10, 0x400
    add a2, a2, s10
    lhu s10, 0(a2)
    slli s11, a3, 15
    srli s11, s11, 23
    li t4, 512
    bgeu s10, t4, 3f
    beq s10, s11, 3f
    slli s10, s10, 4
    lui t4, 0x19648
    add s10, s10, t4
    lw t4, 8(s10)
    bne t4, a1, 3f
    sw zero, 0(s10)
3:
    sh s11, 0(a2)
.Ldr_install:
    srli t4, a3, 17
    slli t4, t4, 17
    addi t3, a5, 0x40
    andi s10, a3, -256
    or s10, s10, t3
    ori s11, a1, 1
    slli t3, t3, 10
    or t4, t4, t3
    or t4, t4, s6
    sw t4, 0(t2)
    sw a1, 8(t2)
    lw t4, 76(t0)
    addi t4, t4, 1
    sw t4, 76(t0)
    andi t3, a3, 0xff
    add t2, a1, t3
    jr t6

vl_dw_c_refill:
    li t3, 1
    j .Lvl_d_c_refill
vl_dr_c_refill:
    li t3, 0
.Lvl_d_c_refill:
    addi sp, sp, -64
    sw ra, 0(sp)
    sw gp, 4(sp)
    sw tp, 8(sp)
    sw t0, 12(sp)
    sw t1, 16(sp)
    sw t5, 20(sp)
    sw t6, 24(sp)
    sw a0, 28(sp)
    sw a2, 32(sp)
    sw a3, 36(sp)
    sw a4, 40(sp)
    sw a5, 44(sp)
    sw a6, 48(sp)
    sw a7, 52(sp)
    sw t3, 56(sp)
    lui t4, 0x1964f
    addi t4, t4, -0x400
    lw a0, 116(t4)
    mv a1, a3
    mv a2, a5
    mv a3, t3
    lw t2, 120(t4)
    jalr ra, t2
    mv t2, a0
    lw t3, 56(sp)
    lw ra, 0(sp)
    lw gp, 4(sp)
    lw tp, 8(sp)
    lw t0, 12(sp)
    lw t1, 16(sp)
    lw t5, 20(sp)
    lw t6, 24(sp)
    lw a0, 28(sp)
    lw a2, 32(sp)
    lw a3, 36(sp)
    lw a4, 40(sp)
    lw a5, 44(sp)
    lw a6, 48(sp)
    lw a7, 52(sp)
    addi sp, sp, 64
    lui t4, 0x1964f
    addi t4, t4, -0x400
    lw s6, 124(t4)
    li s10, 0x80
    lui s5, 0xdead
    beqz t2, exit_done
    beqz t3, 1f
    andi t2, t2, -256
1:
    jr t6

fast_ld64_rvc:
    andi t2, a3, 7
    bnez t2, exit_done
    addi t4, a5, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    andi t3, a3, -256
    or t3, t3, t4
    bne t3, s10, 3f
    andi t2, s11, -2
    andi t3, a3, 0xff
    add t2, t2, t3
    j 2f
3:
    slli t2, a3, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x19648
    add t2, t2, t3
    srli t3, a3, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, 1f
    lw t2, 8(t2)
    andi t3, a3, -256
    addi t4, a5, 0x40
    or s10, t3, t4
    ori s11, t2, 1
    andi t3, a3, 0xff
    add t2, t2, t3
2:
    lw t0, 0(t2)
    lw t1, 4(t2)
    bltz t5, wr_fd_pc2
    mv a0, t5
    j wr_rd_pc2
1:
    la t6, 2b
    j vl_dr_refill

fast_sd64_rvc:
    andi t2, a3, 7
    bnez t2, exit_done
    addi t4, a5, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    andi t3, a3, -256
    or t3, t3, t4
    bne t3, s10, 3f
    andi t3, s11, 1
    bnez t3, 3f
    andi t3, a3, 0xff
    add t2, s11, t3
    sw t0, 0(t2)
    sw t1, 4(t2)
    j next_pc2
3:
    slli t2, a3, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x1964a
    add t2, t2, t3
    srli t3, a3, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, 1f
    lw t2, 8(t2)
2:
    andi t3, a3, -256
    addi t4, a5, 0x40
    or s10, t3, t4
    mv s11, t2
    andi t3, a3, 0xff
    add t2, t2, t3
    sw t0, 0(t2)
    sw t1, 4(t2)
    j next_pc2
1:
    la t6, 2b
    j vl_dw_refill

fast_lw_rvc:
    andi t2, a3, 3
    bnez t2, exit_done
    addi t4, a5, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    andi t3, a3, -256
    or t3, t3, t4
    bne t3, s10, 3f
    andi t2, s11, -2
    andi t3, a3, 0xff
    add t2, t2, t3
    j 2f
3:
    slli t2, a3, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x19648
    add t2, t2, t3
    srli t3, a3, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, 1f
    lw t2, 8(t2)
    andi t3, a3, -256
    addi t4, a5, 0x40
    or s10, t3, t4
    ori s11, t2, 1
    andi t3, a3, 0xff
    add t2, t2, t3
2:
    lw t0, 0(t2)
    srai t1, t0, 31
    mv a0, t5
    j wr_rd_pc2
1:
    la t6, 2b
    j vl_dr_refill

fast_sw_rvc:
    andi t2, a3, 3
    bnez t2, exit_done
    addi t4, a5, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    andi t3, a3, -256
    or t3, t3, t4
    bne t3, s10, 3f
    andi t3, s11, 1
    bnez t3, 3f
    andi t3, a3, 0xff
    add t2, s11, t3
    sw t0, 0(t2)
    j next_pc2
3:
    slli t2, a3, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x1964a
    add t2, t2, t3
    srli t3, a3, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, 1f
    lw t2, 8(t2)
2:
    andi t3, a3, -256
    addi t4, a5, 0x40
    or s10, t3, t4
    mv s11, t2
    andi t3, a3, 0xff
    add t2, t2, t3
    sw t0, 0(t2)
    j next_pc2
1:
    la t6, 2b
    j vl_dw_refill

vl_dw_refill:
    lui a0, 0x1964f
    addi a0, a0, -0x400
    lw t3, 0x254(s0)
    srli t3, t3, 28
    li t4, 8
    bne t3, t4, exit_done
    addi t3, a5, 0x40
    li t4, 0x80
    bgeu t3, t4, exit_done
    srli t5, a3, 12
    slli t3, a5, 20
    or t5, t5, t3
    srli t3, a5, 12
    srli t4, t5, 9
    xor t4, t5, t4
    srli a1, t5, 18
    xor t4, t4, a1
    slli t4, t4, 23
    srli t4, t4, 19
    lui a1, 0x19679
    add t4, t4, a1
    lw a1, 12(t4)
    andi s10, a1, -256
    lw s11, 60(a0)
    bne s10, s11, vl_dw_c_refill
    andi s10, a1, 0x85
    li s11, 0x85
    bne s10, s11, vl_dw_c_refill
    lw s10, 0(t4)
    bne s10, t5, vl_dw_c_refill
    lw s10, 4(t4)
    bne s10, t3, vl_dw_c_refill
    lw s10, 0x27c(s0)
    andi a1, a1, 0x10
    beqz s10, 1f
    bnez a1, vl_dw_c_refill
    j 2f
1:
    beqz a1, exit_done
2:
    lw t5, 8(t4)
    srli t3, a3, 8
    andi t3, t3, 15
    slli t3, t3, 8
    or t5, t5, t3
    lui t3, 0x80000
    sub t5, t5, t3
    lw t3, 64(a0)
    bgeu t5, t3, exit_done
    lw t3, 40(a0)
    bnez t3, vl_dw_refill_smp
    srli t3, t5, 8
    lw a1, 68(a0)
    and a1, t3, a1
    slli s10, a1, 3
    lui s11, 0x19646
    add s10, s10, s11
    lui s11, 0x80000
    or s11, t3, s11
    lui t5, 0xc0000
    addi t5, t5, -1
    lw t4, 0(s10)
    and t3, t4, t5
    beq t3, s11, 3f
    lw t4, 4(s10)
    and t3, t4, t5
    bne t3, s11, vl_dw_c_refill
    lui t5, 0x40000
    or t4, t4, t5
    sw t4, 4(s10)
    slli s10, a1, 1
    ori s10, s10, 1
    li s11, 0
    j 4f
3:
    lui t5, 0x40000
    or t4, t4, t5
    sw t4, 0(s10)
    slli s10, a1, 1
    li s11, 1
4:
    lui t5, 0x19647
    add a1, a1, t5
    sb s11, 0(a1)
    slli a1, s10, 8
    lui s11, 0x19650
    add a1, a1, s11
    slli s10, s10, 1
    lui s11, 0x1964e
    addi s11, s11, 0x400
    add s10, s10, s11
    lhu s11, 0(s10)
    slli t5, a3, 15
    srli t5, t5, 23
    li t4, 512
    bgeu s11, t4, 5f
    beq s11, t5, 5f
    slli s11, s11, 4
    lui t4, 0x1964a
    add s11, s11, t4
    lw t4, 8(s11)
    bne t4, a1, 5f
    sw zero, 0(s11)
5:
    sh t5, 0(s10)
    j .Ldw_install

vl_dw_refill_smp:
    srli a1, t5, 8
    andi a1, a1, 127
    slli s10, a1, 3
    lui s11, 0x19678
    add s10, s10, s11
    lw s11, 72(a0)
    or s11, t5, s11
    ori s11, s11, 1
    lw t4, 0(s10)
    beq t4, s11, 1f
    lw t4, 4(s10)
    bne t4, s11, vl_dw_c_refill
    slli s10, a1, 1
    ori s10, s10, 1
    li s11, 0
    j 2f
1:
    slli s10, a1, 1
    li s11, 1
2:
    lui t5, 0x19679
    addi t5, t5, -0x800
    add a1, a1, t5
    sb s11, 0(a1)
    slli a1, s10, 8
    lui s11, 0x19660
    add a1, a1, s11
    slli s10, s10, 1
    lui s11, 0x19678
    addi s11, s11, 0x600
    add s10, s10, s11
    lhu s11, 0(s10)
    slli t5, a3, 15
    srli t5, t5, 23
    li t4, 512
    bgeu s11, t4, 3f
    beq s11, t5, 3f
    slli s11, s11, 4
    lui t4, 0x1964a
    add s11, s11, t4
    lw t4, 8(s11)
    bne t4, a1, 3f
    sw zero, 0(s11)
3:
    sh t5, 0(s10)
.Ldw_install:
    srli t4, a3, 17
    slli t4, t4, 17
    addi t3, a5, 0x40
    slli t3, t3, 10
    or t4, t4, t3
    or t4, t4, s6
    sw t4, 0(t2)
    sw a1, 8(t2)
    lw t4, 76(a0)
    addi t4, t4, 1
    sw t4, 76(a0)
    mv t2, a1
    jr t6

decode_rvi:
    andi a3, a2, 0x7c
    srli a0, a2, 7
    andi a0, a0, 31
    srli a4, a2, 12
    andi a4, a4, 7
    srli a1, a2, 15
    andi a1, a1, 31
    beqz a3, rvi_load
    li a5, 0x10
    beq a3, a5, rvi_opimm
    li a5, 0x60
    beq a3, a5, rvi_branch
    li a5, 0x30
    beq a3, a5, rvi_op
    li a5, 0x20
    beq a3, a5, rvi_store
    li a5, 0x38
    beq a3, a5, rvi_op32
    li a5, 0x18
    beq a3, a5, rvi_opimm32
    li a5, 0x14
    beq a3, a5, rvi_auipc
    li a5, 0x6c
    beq a3, a5, rvi_jal
    li a5, 0x34
    beq a3, a5, rvi_lui
    li a5, 0x2c
    beq a3, a5, rvi_amo
    li a5, 0x0c
    beq a3, a5, rvi_fence
    li a5, 0x64
    beq a3, a5, rvi_jalr
    li a5, 0x70
    beq a3, a5, rvi_sys
    andi a5, a3, -0x21
    li t0, 4
    beq a5, t0, rvi_fp_mem
    j exit_done

rvi_fence:
    bnez a4, exit_done
    lui t0, 0x1964f
    addi t0, t0, -0x400
    lw t1, 40(t0)
    beqz t1, next_pc4
    lui t1, 0xa00
    and t1, a2, t1
    beqz t1, 1f
    lw t1, 84(t0)
    beqz t1, exit_done
    lw t2, 0(t1)
    bnez t2, exit_done
    lw t1, 88(t0)
    lw t2, 0(t1)
    lw t3, 92(t0)
    bne t2, t3, exit_done
    lw t1, 100(t0)
    lw t2, 0(t1)
    lw t3, 96(t0)
    bne t2, t3, exit_done
1:
    fence rw, rw
    j next_pc4

rvi_amo:
    li t1, 2
    beq a4, t1, 1f
    li t1, 3
    bne a4, t1, exit_done
1:
    srli t6, a2, 27
    lui t0, 0x1964f
    addi t0, t0, -0x400
    lw t1, 40(t0)
    beqz t1, 0f
    li t1, 2
    beq t6, t1, exit_done
    li t1, 3
    beq t6, t1, exit_done
    slli t1, a2, 5
    bgez t1, 0f
    lw t1, 84(t0)
    beqz t1, exit_done
    lw t2, 0(t1)
    bnez t2, exit_done
    lw t1, 88(t0)
    lw t2, 0(t1)
    lw t3, 92(t0)
    bne t2, t3, exit_done
    lw t1, 100(t0)
    lw t2, 0(t1)
    lw t3, 96(t0)
    bne t2, t3, exit_done
    fence rw, rw
0:
    beqz t6, 2f
    li t1, 1
    beq t6, t1, 2f
    li t1, 2
    beq t6, t1, 2f
    li t1, 3
    beq t6, t1, 2f
    li t1, 4
    beq t6, t1, 2f
    li t1, 8
    beq t6, t1, 2f
    li t1, 12
    bne t6, t1, exit_done
2:
    li t1, 10
    beq a1, t1, 3f
    li t1, 11
    beq a1, t1, 6f
    li t1, 2
    beq a1, t1, 4f
    beqz a1, exit_done
    slli a1, a1, 3
    add a1, s0, a1
    lw a3, 0(a1)
    lw a5, 4(a1)
    j 5f
3:
    mv a3, ra
    mv a5, gp
    j 5f
6:
    mv a3, a6
    mv a5, a7
    j 5f
4:
    mv a3, s8
    mv a5, s9
5:
    li t1, 1
    sll t1, t1, a4
    addi t1, t1, -1
    and t1, a3, t1
    bnez t1, exit_done
    li t1, 2
    beq t6, t1, amo_lr
    li t1, 3
    bne t6, t1, amo_vl_dw
    lw t1, 0x284(s0)
    beqz t1, amo_sc_fail
    lw t1, 0x270(s0)
    bne t1, a3, amo_sc_fail
    lw t1, 0x274(s0)
    bne t1, a5, amo_sc_fail
amo_vl_dw:
    slli t2, a3, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x1964a
    add t2, t2, t3
    addi t4, a5, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    srli t3, a3, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, exit_done
    lw t2, 8(t2)
    andi t3, a3, 0xff
    add t2, t2, t3
    srli t5, a2, 20
    andi t5, t5, 31
    beqz t5, amo_rs2_z
    li t1, 10
    beq t5, t1, amo_rs2_a0
    li t1, 11
    beq t5, t1, amo_rs2_a1
    li t1, 2
    beq t5, t1, amo_rs2_sp
    slli t5, t5, 3
    add t5, s0, t5
    lw t3, 0(t5)
    lw t4, 4(t5)
    j amo_exec
amo_rs2_z:
    li t3, 0
    li t4, 0
    j amo_exec
amo_rs2_a0:
    mv t3, ra
    mv t4, gp
    j amo_exec
amo_rs2_a1:
    mv t3, a6
    mv t4, a7
    j amo_exec
amo_rs2_sp:
    mv t3, s8
    mv t4, s9
amo_exec:
    li t1, 3
    beq t6, t1, amo_sc_do
    li t1, 2
    beq a4, t1, amo_w
    lw t0, 0(t2)
    lw t1, 4(t2)
    beqz t6, amo_d_add
    li a5, 1
    beq t6, a5, amo_d_swap
    li a5, 4
    beq t6, a5, amo_d_xor
    li a5, 8
    beq t6, a5, amo_d_or
    and t3, t0, t3
    and t4, t1, t4
    sw t3, 0(t2)
    sw t4, 4(t2)
    j wr_rd_pc4
amo_d_add:
    add t5, t0, t3
    sltu a5, t5, t0
    add t4, t1, t4
    add t4, t4, a5
    sw t5, 0(t2)
    sw t4, 4(t2)
    j wr_rd_pc4
amo_d_swap:
    sw t3, 0(t2)
    sw t4, 4(t2)
    j wr_rd_pc4
amo_d_xor:
    xor t3, t0, t3
    xor t4, t1, t4
    sw t3, 0(t2)
    sw t4, 4(t2)
    j wr_rd_pc4
amo_d_or:
    or t3, t0, t3
    or t4, t1, t4
    sw t3, 0(t2)
    sw t4, 4(t2)
    j wr_rd_pc4
amo_w:
    lw t0, 0(t2)
    srai t1, t0, 31
    beqz t6, amo_w_add
    li a5, 1
    beq t6, a5, amo_w_swap
    li a5, 4
    beq t6, a5, amo_w_xor
    li a5, 8
    beq t6, a5, amo_w_or
    and t3, t0, t3
    sw t3, 0(t2)
    j wr_rd_pc4
amo_w_add:
    add t3, t0, t3
    sw t3, 0(t2)
    j wr_rd_pc4
amo_w_swap:
    sw t3, 0(t2)
    j wr_rd_pc4
amo_w_xor:
    xor t3, t0, t3
    sw t3, 0(t2)
    j wr_rd_pc4
amo_w_or:
    or t3, t0, t3
    sw t3, 0(t2)
    j wr_rd_pc4
amo_lr:
    slli t2, a3, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x19648
    add t2, t2, t3
    addi t4, a5, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    srli t3, a3, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, exit_done
    lw t2, 8(t2)
    andi t3, a3, 0xff
    add t2, t2, t3
    lw t0, 0(t2)
    li t3, 2
    beq a4, t3, 1f
    lw t1, 4(t2)
    j 2f
1:
    srai t1, t0, 31
2:
    sw a3, 0x270(s0)
    sw a5, 0x274(s0)
    li t3, 1
    sw t3, 0x284(s0)
    j wr_rd_pc4
amo_sc_do:
    sw t3, 0(t2)
    li t1, 2
    beq a4, t1, 1f
    sw t4, 4(t2)
1:
    sw zero, 0x284(s0)
    li t0, 0
    li t1, 0
    j wr_rd_pc4
amo_sc_fail:
    sw zero, 0x284(s0)
    li t0, 1
    li t1, 0
    j wr_rd_pc4

rvi_lui:
    beqz a0, next_pc4
    lui t2, 0xfffff
    and t0, a2, t2
    srai t1, t0, 31
    j wr_rd_pc4

rvi_auipc:
    beqz a0, next_pc4
    lui t2, 0xfffff
    and t3, a2, t2
    add t0, s2, t3
    sltu t4, t0, s2
    srai t5, t3, 31
    add t1, s3, t5
    add t1, t1, t4
    j wr_rd_pc4

rvi_jal:
    srli t0, a2, 20
    andi t0, t0, 0x7fe
    srli t1, a2, 20
    andi t1, t1, 1
    slli t1, t1, 11
    or t0, t0, t1
    lui t2, 0xff
    and t1, a2, t2
    or t0, t0, t1
    srli t1, a2, 31
    neg t1, t1
    slli t1, t1, 20
    or t0, t0, t1
    beqz a0, 1f
    addi t2, s2, 4
    sltu t3, t2, s2
    add t3, s3, t3
    li t5, 10
    beq a0, t5, 2f
    li t5, 11
    beq a0, t5, 4f
    li t5, 2
    beq a0, t5, 3f
    slli t4, a0, 3
    add t4, s0, t4
    sw t2, 0(t4)
    sw t3, 4(t4)
    j 1f
2:
    mv ra, t2
    mv gp, t3
    j 1f
4:
    mv a6, t2
    mv a7, t3
    j 1f
3:
    mv s8, t2
    mv s9, t3
1:
    add t1, s2, t0
    sltu t2, t1, s2
    srai t3, t0, 31
    mv s2, t1
    add s3, s3, t3
    add s3, s3, t2
    li tp, 0
    addi s7, s7, -1
    j jit_probe_back

rvi_jalr:
    srai t6, a2, 20
    li t2, 10
    beq a1, t2, 2f
    li t2, 11
    beq a1, t2, 9f
    li t2, 2
    beq a1, t2, 3f
    beqz a1, 4f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    lw t1, 4(a1)
    j 5f
2:
    mv t0, ra
    mv t1, gp
    j 5f
9:
    mv t0, a6
    mv t1, a7
    j 5f
3:
    mv t0, s8
    mv t1, s9
    j 5f
4:
    li t0, 0
    li t1, 0
5:
    add t2, t0, t6
    sltu t3, t2, t0
    srai t4, t6, 31
    add t1, t1, t4
    add t1, t1, t3
    andi t2, t2, -2
    beqz a0, 1f
    addi t3, s2, 4
    sltu t4, t3, s2
    add t4, s3, t4
    li a5, 10
    beq a0, a5, 6f
    li a5, 11
    beq a0, a5, 8f
    li a5, 2
    beq a0, a5, 7f
    slli t5, a0, 3
    add t5, s0, t5
    sw t3, 0(t5)
    sw t4, 4(t5)
    j 1f
6:
    mv ra, t3
    mv gp, t4
    j 1f
8:
    mv a6, t3
    mv a7, t4
    j 1f
7:
    mv s8, t3
    mv s9, t4
1:
    mv s2, t2
    mv s3, t1
    li tp, 0
    addi s7, s7, -1
    j jit_probe_back

rvi_branch:
    srli t5, a2, 20
    andi t5, t5, 31
    li t0, 0
    beqz a1, 1f
    li t1, 10
    beq a1, t1, br_r1_a0
    li t1, 11
    beq a1, t1, br_r1_a1
    li t1, 2
    beq a1, t1, br_r1_sp
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    j 1f
br_r1_a0:
    mv t0, ra
    li a1, 1
    j 1f
br_r1_a1:
    mv t0, a6
    li a1, 3
    j 1f
br_r1_sp:
    mv t0, s8
    li a1, 2
1:
    li t2, 0
    beqz t5, 2f
    li t1, 10
    beq t5, t1, br_r2_a0
    li t1, 11
    beq t5, t1, br_r2_a1
    li t1, 2
    beq t5, t1, br_r2_sp
    slli t5, t5, 3
    add t5, s0, t5
    lw t2, 0(t5)
    j 2f
br_r2_a0:
    mv t2, ra
    li t5, 1
    j 2f
br_r2_a1:
    mv t2, a6
    li t5, 3
    j 2f
br_r2_sp:
    mv t2, s8
    li t5, 2
2:
    sltiu a5, a4, 2
    beqz a5, br_high
    beq t0, t2, br_high
    bnez a4, br_take
    j next_pc4
br_high:
    li t1, 0
    beqz a1, 3f
    li t4, 1
    beq a1, t4, 11f
    li t4, 2
    beq a1, t4, 12f
    li t4, 3
    beq a1, t4, 15f
    lw t1, 4(a1)
    j 3f
11:
    mv t1, gp
    j 3f
12:
    mv t1, s9
    j 3f
15:
    mv t1, a7
3:
    li t3, 0
    beqz t5, 4f
    li t4, 1
    beq t5, t4, 13f
    li t4, 2
    beq t5, t4, 14f
    li t4, 3
    beq t5, t4, 16f
    lw t3, 4(t5)
    j 4f
13:
    mv t3, gp
    j 4f
14:
    mv t3, s9
    j 4f
16:
    mv t3, a7
4:
    sltiu a5, a4, 2
    bnez a5, br_eq_hi
    li a5, 4
    bltu a4, a5, exit_done
    beq t1, t3, br_low
    li a5, 6
    bgeu a4, a5, br_unsigned
    slt t4, t1, t3
    j br_cmp
br_unsigned:
    sltu t4, t1, t3
    j br_cmp
br_low:
    sltu t4, t0, t2
br_cmp:
    andi a4, a4, 1
    xor t4, t4, a4
    bnez t4, br_take
    j next_pc4
br_eq_hi:
    xor t4, t1, t3
    snez t4, t4
    beq t4, a4, br_take
    j next_pc4

br_take:
    srli t0, a2, 7
    andi t0, t0, 0x1e
    srli t1, a2, 20
    andi t1, t1, 0x7e0
    or t0, t0, t1
    srli t1, a2, 7
    andi t1, t1, 1
    slli t1, t1, 11
    or t0, t0, t1
    srai t3, a2, 31
    slli t1, t3, 12
    or t0, t0, t1
    add t1, s2, t0
    sltu t2, t1, s2
    mv s2, t1
    add s3, s3, t3
    add s3, s3, t2
    li tp, 0
    addi s7, s7, -1
    j jit_probe_back

rvi_load:
    li t2, 7
    beq a4, t2, exit_done
rvi_load_ea:
    srai t6, a2, 20
    beqz a1, 4f
    li t2, 10
    beq a1, t2, 3f
    li t2, 11
    beq a1, t2, 5f
    li t2, 2
    beq a1, t2, 1f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    lw t1, 4(a1)
    j 2f
1:
    mv t0, s8
    mv t1, s9
    j 2f
3:
    mv t0, ra
    mv t1, gp
    j 2f
5:
    mv t0, a6
    mv t1, a7
    j 2f
4:
    mv a3, t6
    srai a5, t6, 31
    j 7f
2:
    add a3, t0, t6
    sltu t2, a3, t0
    srai t3, t6, 31
    add a5, t1, t3
    add a5, a5, t2
7:
    andi t2, a4, 3
    li t3, 1
    sll t3, t3, t2
    addi t3, t3, -1
    and t2, a3, t3
    bnez t2, exit_done
    addi t4, a5, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    andi t3, a3, -256
    or t3, t3, t4
    bne t3, s10, 6f
    andi t2, s11, -2
    andi t3, a3, 0xff
    add t2, t2, t3
    j rvi_load_do
6:
    slli t2, a3, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x19648
    add t2, t2, t3
    srli t3, a3, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, rvi_load_refill
    lw t2, 8(t2)
    andi t3, a3, -256
    addi t4, a5, 0x40
    or s10, t3, t4
    ori s11, t2, 1
    andi t3, a3, 0xff
    add t2, t2, t3
rvi_load_do:
    li t3, 3
    beq a4, t3, rvi_ld
    li t3, 2
    beq a4, t3, rvi_lw
    li t3, 6
    beq a4, t3, rvi_lwu
    li t3, 4
    beq a4, t3, rvi_lbu
    beqz a4, rvi_lb
    li t3, 5
    beq a4, t3, rvi_lhu
    bltz a4, rvi_fp_ld_done
    lh t0, 0(t2)
    srai t1, t0, 31
    j wr_rd_pc4
rvi_load_refill:
    la t6, rvi_load_do
    j vl_dr_refill
rvi_ld:
    lw t0, 0(t2)
    lw t1, 4(t2)
    j wr_rd_pc4
rvi_lw:
    lw t0, 0(t2)
    srai t1, t0, 31
    j wr_rd_pc4
rvi_lwu:
    lw t0, 0(t2)
    li t1, 0
    j wr_rd_pc4
rvi_lbu:
    lbu t0, 0(t2)
    li t1, 0
    j wr_rd_pc4
rvi_lb:
    lb t0, 0(t2)
    srai t1, t0, 31
    j wr_rd_pc4
rvi_lhu:
    lhu t0, 0(t2)
    li t1, 0
    j wr_rd_pc4

rvi_store:
    li t2, 3
    bltu t2, a4, exit_done
rvi_store_ea:
    srai t6, a2, 20
    andi t6, t6, -32
    or t6, t6, a0
    beqz a1, 4f
    li t2, 10
    beq a1, t2, 3f
    li t2, 11
    beq a1, t2, 5f
    li t2, 2
    beq a1, t2, 1f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    lw t1, 4(a1)
    j 2f
1:
    mv t0, s8
    mv t1, s9
    j 2f
3:
    mv t0, ra
    mv t1, gp
    j 2f
5:
    mv t0, a6
    mv t1, a7
    j 2f
4:
    mv a3, t6
    srai a5, t6, 31
    j 7f
2:
    add a3, t0, t6
    sltu t2, a3, t0
    srai t3, t6, 31
    add a5, t1, t3
    add a5, a5, t2
7:
    andi t2, a4, 3
    li t3, 1
    sll t3, t3, t2
    addi t3, t3, -1
    and t2, a3, t3
    bnez t2, exit_done
    addi t4, a5, 0x40
    srli t3, t4, 7
    bnez t3, exit_done
    andi t3, a3, -256
    or t3, t3, t4
    bne t3, s10, 10f
    andi t3, s11, 1
    bnez t3, 10f
    andi t3, a3, 0xff
    add t2, s11, t3
    j 13f
10:
    slli t2, a3, 15
    srli t2, t2, 23
    slli t2, t2, 4
    lui t3, 0x1964a
    add t2, t2, t3
    srli t3, a3, 17
    slli t3, t3, 17
    slli t4, t4, 10
    or t4, t4, t3
    or t4, t4, s6
    lw t3, 0(t2)
    bne t3, t4, 11f
    lw t2, 8(t2)
12:
    andi t3, a3, -256
    addi t4, a5, 0x40
    or s10, t3, t4
    mv s11, t2
    andi t3, a3, 0xff
    add t2, t2, t3
    j 13f
11:
    la t6, 12b
    j vl_dw_refill
13:
    srli t5, a2, 20
    andi t5, t5, 31
    bltz a4, rvi_fp_st_done
    beqz t5, rvi_st_zero
    li t3, 10
    beq t5, t3, rvi_st_a0
    li t3, 11
    beq t5, t3, rvi_st_a1
    li t3, 2
    beq t5, t3, rvi_st_sp
    slli t5, t5, 3
    add t5, s0, t5
    lw t0, 0(t5)
    li t3, 3
    beq a4, t3, rvi_sd
    li t3, 2
    beq a4, t3, rvi_sw
    beqz a4, rvi_sb
    sh t0, 0(t2)
    j next_pc4
rvi_st_a0:
    mv t0, ra
    mv t1, gp
    j rvi_st_reg
rvi_st_a1:
    mv t0, a6
    mv t1, a7
    j rvi_st_reg
rvi_st_sp:
    mv t0, s8
    mv t1, s9
rvi_st_reg:
    li t3, 3
    beq a4, t3, 1f
    li t3, 2
    beq a4, t3, rvi_sw
    beqz a4, rvi_sb
    sh t0, 0(t2)
    j next_pc4
1:
    sw t0, 0(t2)
    sw t1, 4(t2)
    j next_pc4
rvi_st_zero:
    li t3, 3
    beq a4, t3, rvi_sd_z
    li t3, 2
    beq a4, t3, rvi_sw_z
    beqz a4, rvi_sb_z
    sh zero, 0(t2)
    j next_pc4
rvi_sd_z:
    sw zero, 0(t2)
    sw zero, 4(t2)
    j next_pc4
rvi_sw_z:
    sw zero, 0(t2)
    j next_pc4
rvi_sb_z:
    sb zero, 0(t2)
    j next_pc4
rvi_sd:
    lw t1, 4(t5)
    sw t0, 0(t2)
    sw t1, 4(t2)
    j next_pc4
rvi_sw:
    sw t0, 0(t2)
    j next_pc4
rvi_sb:
    sb t0, 0(t2)
    j next_pc4

rvi_opimm:
    beqz a0, next_pc4
    srai t6, a2, 20
    beqz a1, oi_rs1_zero
    li t2, 10
    beq a1, t2, oi_rs1_a0
    li t2, 11
    beq a1, t2, oi_rs1_a1
    li t2, 2
    beq a1, t2, oi_rs1_sp
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    li a5, 7
    beq a4, a5, oi_andi
    lw t1, 4(a1)
    j oi_dispatch
oi_rs1_zero:
    beqz a4, oi_li
    li a5, 7
    beq a4, a5, oi_andi_z
    li t0, 0
    li t1, 0
    j oi_dispatch
oi_li:
    mv t0, t6
    srai t1, t6, 31
    j wr_rd_pc4
oi_rs1_a0:
    mv t0, ra
    mv t1, gp
    li a5, 7
    beq a4, a5, oi_andi_reg
    j oi_dispatch
oi_rs1_a1:
    mv t0, a6
    mv t1, a7
    li a5, 7
    beq a4, a5, oi_andi_reg
    j oi_dispatch
oi_rs1_sp:
    mv t0, s8
    mv t1, s9
    li a5, 7
    beq a4, a5, oi_andi_reg
oi_dispatch:
    beqz a4, oi_addi
    li a5, 1
    beq a4, a5, oi_slli
    li a5, 5
    beq a4, a5, oi_srxi
    li a5, 6
    beq a4, a5, oi_ori
    li a5, 4
    beq a4, a5, oi_xori
    li a5, 3
    beq a4, a5, oi_sltiu
    srai t3, t6, 31
    blt t1, t3, oi_set1
    bne t1, t3, oi_set0
    sltu t0, t0, t6
    li t1, 0
    j wr_rd_pc4
oi_sltiu:
    srai t3, t6, 31
    bltu t1, t3, oi_set1
    bne t1, t3, oi_set0
    sltu t0, t0, t6
    li t1, 0
    j wr_rd_pc4
oi_set1:
    li t0, 1
    li t1, 0
    j wr_rd_pc4
oi_set0:
    li t0, 0
    li t1, 0
    j wr_rd_pc4
oi_addi:
    add t2, t0, t6
    sltu t3, t2, t0
    srai t4, t6, 31
    add t1, t1, t4
    add t1, t1, t3
    mv t0, t2
    j wr_rd_pc4
oi_andi:
    and t0, t0, t6
    bltz t6, 1f
    li t1, 0
    j wr_rd_pc4
1:
    lw t1, 4(a1)
    j wr_rd_pc4
oi_andi_reg:
    and t0, t0, t6
    srai t3, t6, 31
    and t1, t1, t3
    j wr_rd_pc4
oi_andi_z:
    li t0, 0
    li t1, 0
    j wr_rd_pc4
oi_ori:
    or t0, t0, t6
    srai t3, t6, 31
    or t1, t1, t3
    j wr_rd_pc4
oi_xori:
    xor t0, t0, t6
    srai t3, t6, 31
    xor t1, t1, t3
    j wr_rd_pc4
oi_slli:
    srli t3, a2, 26
    bnez t3, exit_done
    andi t2, t6, 63
    beqz t2, wr_rd_pc4
    li t4, 32
    bgeu t2, t4, 1f
    sub t4, t4, t2
    sll t1, t1, t2
    srl t3, t0, t4
    or t1, t1, t3
    sll t0, t0, t2
    j wr_rd_pc4
1:
    sll t1, t0, t2
    li t0, 0
    j wr_rd_pc4
oi_srxi:
    srli t3, a2, 26
    andi t2, t6, 63
    beqz t3, oi_srli
    li t4, 0x10
    bne t3, t4, exit_done
    beqz t2, wr_rd_pc4
    li t4, 32
    bgeu t2, t4, 1f
    sub t4, t4, t2
    srl t0, t0, t2
    sll t3, t1, t4
    or t0, t0, t3
    sra t1, t1, t2
    j wr_rd_pc4
1:
    sra t0, t1, t2
    srai t1, t1, 31
    j wr_rd_pc4
oi_srli:
    beqz t2, wr_rd_pc4
    li t4, 32
    bgeu t2, t4, 1f
    sub t4, t4, t2
    srl t0, t0, t2
    sll t3, t1, t4
    or t0, t0, t3
    srl t1, t1, t2
    j wr_rd_pc4
1:
    srl t0, t1, t2
    li t1, 0
    j wr_rd_pc4

rvi_opimm32:
    beqz a0, next_pc4
    srai t6, a2, 20
    li t0, 0
    beqz a1, 1f
    li t2, 10
    beq a1, t2, 3f
    li t2, 11
    beq a1, t2, 5f
    li t2, 2
    beq a1, t2, 4f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    j 1f
3:
    mv t0, ra
    j 1f
5:
    mv t0, a6
    j 1f
4:
    mv t0, s8
1:
    beqz a4, oiw_addiw
    li a5, 1
    beq a4, a5, oiw_slliw
    li a5, 5
    bne a4, a5, exit_done
    srli t3, a2, 25
    andi t2, t6, 31
    beqz t3, 2f
    li t4, 0x20
    bne t3, t4, exit_done
    sra t0, t0, t2
    srai t1, t0, 31
    j wr_rd_pc4
2:
    srl t0, t0, t2
    srai t1, t0, 31
    j wr_rd_pc4
oiw_slliw:
    srli t3, a2, 25
    bnez t3, exit_done
    andi t2, t6, 31
    sll t0, t0, t2
    srai t1, t0, 31
    j wr_rd_pc4
oiw_addiw:
    add t0, t0, t6
    srai t1, t0, 31
    j wr_rd_pc4

rvi_op:
    srli t6, a2, 25
    beqz t6, 1f
    li t3, 0x20
    beq t6, t3, 1f
    li t3, 1
    bne t6, t3, exit_done
    beqz a4, 1f
    sltiu t3, a4, 4
    bnez t3, exit_done
1:
    beqz a0, next_pc4
    srli t5, a2, 20
    andi t5, t5, 31
    li t0, 0
    li t1, 0
    beqz a1, 2f
    li t4, 10
    beq a1, t4, 11f
    li t4, 11
    beq a1, t4, 15f
    li t4, 2
    beq a1, t4, 12f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    lw t1, 4(a1)
    j 2f
11:
    mv t0, ra
    mv t1, gp
    j 2f
15:
    mv t0, a6
    mv t1, a7
    j 2f
12:
    mv t0, s8
    mv t1, s9
2:
    li t2, 0
    li t3, 0
    beqz t5, 3f
    li t4, 10
    beq t5, t4, 13f
    li t4, 11
    beq t5, t4, 16f
    li t4, 2
    beq t5, t4, 14f
    slli t5, t5, 3
    add t5, s0, t5
    lw t2, 0(t5)
    lw t3, 4(t5)
    j 3f
13:
    mv t2, ra
    mv t3, gp
    j 3f
16:
    mv t2, a6
    mv t3, a7
    j 3f
14:
    mv t2, s8
    mv t3, s9
3:
    li a5, 1
    beq t6, a5, op_m64
    beqz a4, op_addsub
    li a5, 7
    beq a4, a5, op_and
    li a5, 6
    beq a4, a5, op_or
    li a5, 4
    beq a4, a5, op_xor
    li a5, 3
    beq a4, a5, op_sltu
    li a5, 2
    beq a4, a5, op_slt
    li a5, 1
    beq a4, a5, op_sll
    andi t2, t2, 63
    beqz t2, wr_rd_pc4
    li t4, 32
    bnez t6, op_sra
    bgeu t2, t4, 4f
    sub t4, t4, t2
    srl t0, t0, t2
    sll t3, t1, t4
    or t0, t0, t3
    srl t1, t1, t2
    j wr_rd_pc4
4:
    srl t0, t1, t2
    li t1, 0
    j wr_rd_pc4
op_m64:
    beqz a4, op_mul64
    andi t4, a4, 1
    beqz t4, op_sdivrem64
    or t4, t1, t3
    bnez t4, exit_done
    andi t4, a4, 2
    bnez t4, op_remu64
    divu t0, t0, t2
    sltiu t1, t2, 1
    neg t1, t1
    j wr_rd_pc4
op_remu64:
    remu t0, t0, t2
    li t1, 0
    j wr_rd_pc4
op_sdivrem64:
    srai t4, t0, 31
    bne t4, t1, exit_done
    srai t5, t2, 31
    bne t5, t3, exit_done
    andi t4, a4, 2
    bnez t4, op_rem64
    li t4, -1
    bne t2, t4, 1f
    lui t4, 0x80000
    bne t0, t4, 1f
    li t1, 0
    j wr_rd_pc4
1:
    div t0, t0, t2
    srai t1, t0, 31
    j wr_rd_pc4
op_rem64:
    rem t0, t0, t2
    srai t1, t0, 31
    j wr_rd_pc4
op_mul64:
    mulhu t4, t0, t2
    mul t5, t0, t3
    mul t1, t1, t2
    add t1, t1, t5
    add t1, t1, t4
    mul t0, t0, t2
    j wr_rd_pc4
op_sra:
    bgeu t2, t4, 4f
    sub t4, t4, t2
    srl t0, t0, t2
    sll t3, t1, t4
    or t0, t0, t3
    sra t1, t1, t2
    j wr_rd_pc4
4:
    sra t0, t1, t2
    srai t1, t1, 31
    j wr_rd_pc4
op_sll:
    bnez t6, exit_done
    andi t2, t2, 63
    beqz t2, wr_rd_pc4
    li t4, 32
    bgeu t2, t4, 4f
    sub t4, t4, t2
    sll t1, t1, t2
    srl t3, t0, t4
    or t1, t1, t3
    sll t0, t0, t2
    j wr_rd_pc4
4:
    sll t1, t0, t2
    li t0, 0
    j wr_rd_pc4
op_addsub:
    bnez t6, op_sub
    add t4, t0, t2
    sltu t5, t4, t0
    add t1, t1, t3
    add t1, t1, t5
    mv t0, t4
    j wr_rd_pc4
op_sub:
    sltu t5, t0, t2
    sub t0, t0, t2
    sub t1, t1, t3
    sub t1, t1, t5
    j wr_rd_pc4
op_and:
    bnez t6, exit_done
    and t0, t0, t2
    and t1, t1, t3
    j wr_rd_pc4
op_or:
    bnez t6, exit_done
    or t0, t0, t2
    or t1, t1, t3
    j wr_rd_pc4
op_xor:
    bnez t6, exit_done
    xor t0, t0, t2
    xor t1, t1, t3
    j wr_rd_pc4
op_slt:
    bnez t6, exit_done
    blt t1, t3, oi_set1
    bne t1, t3, oi_set0
    sltu t0, t0, t2
    li t1, 0
    j wr_rd_pc4
op_sltu:
    bnez t6, exit_done
    bltu t1, t3, oi_set1
    bne t1, t3, oi_set0
    sltu t0, t0, t2
    li t1, 0
    j wr_rd_pc4

rvi_op32:
    srli t6, a2, 25
    beqz t6, 1f
    li t3, 0x20
    beq t6, t3, 1f
    li t3, 1
    bne t6, t3, exit_done
    beqz a4, 1f
    sltiu t3, a4, 4
    bnez t3, exit_done
1:
    beqz a0, next_pc4
    srli t5, a2, 20
    andi t5, t5, 31
    li t0, 0
    beqz a1, 2f
    li t4, 10
    beq a1, t4, 11f
    li t4, 11
    beq a1, t4, 15f
    li t4, 2
    beq a1, t4, 12f
    slli a1, a1, 3
    add a1, s0, a1
    lw t0, 0(a1)
    j 2f
11:
    mv t0, ra
    j 2f
15:
    mv t0, a6
    j 2f
12:
    mv t0, s8
2:
    li t2, 0
    beqz t5, 3f
    li t4, 10
    beq t5, t4, 13f
    li t4, 11
    beq t5, t4, 16f
    li t4, 2
    beq t5, t4, 14f
    slli t5, t5, 3
    add t5, s0, t5
    lw t2, 0(t5)
    j 3f
13:
    mv t2, ra
    j 3f
16:
    mv t2, a6
    j 3f
14:
    mv t2, s8
3:
    li a5, 1
    beq t6, a5, opw_m
    beqz a4, opw_addsub
    li a5, 1
    beq a4, a5, opw_sllw
    li a5, 5
    bne a4, a5, exit_done
    andi t2, t2, 31
    bnez t6, 4f
    srl t0, t0, t2
    j opw_sext
4:
    sra t0, t0, t2
    j opw_sext
opw_m:
    beqz a4, opw_mul
    li a5, 4
    beq a4, a5, opw_div
    li a5, 5
    beq a4, a5, opw_divu
    li a5, 6
    beq a4, a5, opw_rem
    remu t0, t0, t2
    j opw_sext
opw_div:
    div t0, t0, t2
    j opw_sext
opw_divu:
    divu t0, t0, t2
    j opw_sext
opw_rem:
    rem t0, t0, t2
    j opw_sext
opw_mul:
    mul t0, t0, t2
    j opw_sext
opw_sllw:
    bnez t6, exit_done
    andi t2, t2, 31
    sll t0, t0, t2
    j opw_sext
opw_addsub:
    bnez t6, 4f
    add t0, t0, t2
    j opw_sext
4:
    sub t0, t0, t2
opw_sext:
    srai t1, t0, 31
    j wr_rd_pc4

wr_rd_pc2:
    beqz a0, next_pc2
    li t3, 10
    beq a0, t3, 1f
    li t3, 11
    beq a0, t3, 3f
    li t3, 2
    beq a0, t3, 2f
    slli t2, a0, 3
    add t2, s0, t2
    sw t0, 0(t2)
    sw t1, 4(t2)
    j next_pc2
1:
    mv ra, t0
    mv gp, t1
    j next_pc2
3:
    mv a6, t0
    mv a7, t1
    j next_pc2
2:
    mv s8, t0
    mv s9, t1
next_pc2:
    addi s7, s7, -1
    addi t0, s2, 2
    sltu t1, t0, s2
    mv s2, t0
    add s3, s3, t1
    j fetch_loop

wr_rd_pc4:
    beqz a0, next_pc4
    li t3, 10
    beq a0, t3, 1f
    li t3, 11
    beq a0, t3, 3f
    li t3, 2
    beq a0, t3, 2f
    slli t2, a0, 3
    add t2, s0, t2
    sw t0, 0(t2)
    sw t1, 4(t2)
    j next_pc4
1:
    mv ra, t0
    mv gp, t1
    j next_pc4
3:
    mv a6, t0
    mv a7, t1
    j next_pc4
2:
    mv s8, t0
    mv s9, t1
next_pc4:
    addi s7, s7, -1
    addi t0, s2, 4
    sltu t1, t0, s2
    mv s2, t0
    add s3, s3, t1
    j fetch_loop

exit_done:
    sw a6, 88(s0)
    sw a7, 92(s0)
    sw s2, 0x200(s0)
    sw s3, 0x204(s0)
    sw s8, 16(s0)
    sw s9, 20(s0)
    sw ra, 80(s0)
    sw gp, 84(s0)
    lui t0, 0x1964f
    addi t0, t0, -0x400
    sw s1, 16(t0)
    sw s5, 20(t0)
    sw s4, 24(t0)
    lw a0, 52(t0)
    sub a0, a0, s7
exit_epilogue:
    lw ra, 60(sp)
    lw gp, 56(sp)
    lw tp, 52(sp)
    lw s0, 48(sp)
    lw s1, 44(sp)
    lw s2, 40(sp)
    lw s3, 36(sp)
    lw s4, 32(sp)
    lw s5, 28(sp)
    lw s6, 24(sp)
    lw s7, 20(sp)
    lw s8, 16(sp)
    lw s9, 12(sp)
    lw s10, 8(sp)
    lw s11, 4(sp)
    addi sp, sp, 64
    ret

rvi_sys:
    andi a5, a4, 3
    beqz a5, exit_done
    srli a3, a2, 20
    li t1, 0xc01
    beq a3, t1, sys_time
    lw a2, 0x27c(s0)
    beqz a2, exit_done
    li t1, 0x100
    beq a3, t1, sys_sstatus
    addi t3, a3, -0x140
    sltiu a2, t3, 4
    beqz a2, exit_done
    addi a5, a5, -1
    li t6, 2
    beq a5, t6, exit_done
    slli t3, t3, 3
    add t3, s0, t3
    lw t0, 0x230(t3)
    lw t1, 0x234(t3)
    beqz a5, 1f
    beqz a1, wr_rd_pc4
1:
    andi a2, a4, 4
    beqz a2, sys_read_rs1
    mv a3, a1
    li a4, 0
    j sys_csr_apply
sys_read_rs1:
    li a3, 0
    li a4, 0
    beqz a1, sys_csr_apply
    sw s8, 16(s0)
    sw s9, 20(s0)
    sw ra, 80(s0)
    sw gp, 84(s0)
    sw a6, 88(s0)
    sw a7, 92(s0)
    mv a2, a1
    slli a2, a2, 3
    add a2, a2, s0
    lw a3, 0(a2)
    lw a4, 4(a2)
sys_csr_apply:
    beqz t3, sys_csrrs_done
    beqz a5, 8f
    or a3, t0, a3
    or a4, t1, a4
8:
    sw a3, 0x230(t3)
    sw a4, 0x234(t3)
    j wr_rd_pc4
sys_time:
    li t1, 2
    bne a4, t1, exit_done
    bnez a1, exit_done
    lw t0, 0x260(s0)
    lw t1, 0x264(s0)
    j wr_rd_pc4
sys_sstatus:
    lw t0, 0x208(s0)
    lw t1, 0x20c(s0)
    li t2, 2
    beq a4, t2, sys_csrrs
    bne a1, t2, exit_done
    li t2, 7
    beq a4, t2, sys_csrrci
    li t2, 6
    bne a4, t2, exit_done
    bnez a0, exit_done
sys_set_sie:
    lw a2, 0x210(s0)
    lw a3, 0x218(s0)
    and a2, a2, a3
    bnez a2, exit_done
    ori t2, t0, 2
    sw t2, 0x208(s0)
    j wr_rd_pc4
sys_csrrci:
    andi t2, t0, -3
    sw t2, 0x208(s0)
    j wr_rd_pc4
sys_csrrs:
    beqz a1, wr_rd_pc4
    li t3, 0
    j sys_read_rs1
sys_csrrs_done:
    bnez a4, exit_done
    andi a2, a3, -3
    bnez a2, exit_done
    beqz a3, wr_rd_pc4
    j sys_set_sie

rvi_fp_mem:
    addi a4, a4, -2
    sltiu a5, a4, 2
    beqz a5, exit_done
    ori a4, a4, -6
    j fp_chk_fs
rvc_fsdsp:
    mv a0, a1
rvc_fp_mem64:
fp_chk_fs:
    lw t1, 0x208(s0)
    lui t3, 6
    and t1, t1, t3
    beqz t1, exit_done
    bltz a4, 1f
    andi a4, a4, 4
    bnez a4, rvc_fp_st
    ori t5, a0, -32
    j fast_ld64_rvc
1:
    andi a3, a3, 0x20
    beqz a3, rvi_load_ea
    j rvi_store_ea
rvc_fp_st:
    slli a0, a0, 3
    add a0, a0, s0
    lw t0, 0x100(a0)
    lw t1, 0x104(a0)
    j fast_sd64_rvc

rvi_fp_st_done:
    slli t5, t5, 3
    add t5, s0, t5
    lw t0, 0x100(t5)
    sw t0, 0(t2)
    andi a4, a4, 1
    beqz a4, next_pc4
    lw t1, 0x104(t5)
    sw t1, 4(t2)
    j next_pc4

wr_fd_pc2:
    andi a0, t5, 31
    li t5, 0
    j wr_fd_common
rvi_fp_ld_done:
    lw t0, 0(t2)
    li t1, -1
    andi a4, a4, 1
    beqz a4, 1f
    lw t1, 4(t2)
1:
    li t5, 1
wr_fd_common:
    slli a0, a0, 3
    add a0, a0, s0
    sw t0, 0x100(a0)
    sw t1, 0x104(a0)
    lw a0, 0x208(s0)
    lui a1, 6
    or a0, a0, a1
    sw a0, 0x208(s0)
    bnez t5, next_pc4
    j next_pc2
.size mvpu_fast_interp, .-mvpu_fast_interp

.globl __riscv_save_12, __riscv_save_11, __riscv_save_10, __riscv_save_9, __riscv_save_8
.globl __riscv_save_7, __riscv_save_6, __riscv_save_5, __riscv_save_4
.globl __riscv_save_3, __riscv_save_2, __riscv_save_1, __riscv_save_0
.globl __riscv_restore_12, __riscv_restore_11, __riscv_restore_10, __riscv_restore_9, __riscv_restore_8
.globl __riscv_restore_7, __riscv_restore_6, __riscv_restore_5, __riscv_restore_4
.globl __riscv_restore_3, __riscv_restore_2, __riscv_restore_1, __riscv_restore_0

__riscv_save_12:
    addi sp, sp, -64
    sw s11, 12(sp)
    addi t1, sp, 16
    j .Lrv_sv10
__riscv_save_11:
__riscv_save_10:
__riscv_save_9:
__riscv_save_8:
    addi sp, sp, -48
    mv t1, sp
.Lrv_sv10:
    sw s10, 0(t1)
    sw s9, 4(t1)
    sw s8, 8(t1)
    sw s7, 12(t1)
    addi t1, t1, 16
    j .Lrv_sv6
__riscv_save_7:
__riscv_save_6:
__riscv_save_5:
__riscv_save_4:
    addi sp, sp, -32
    mv t1, sp
.Lrv_sv6:
    sw s6, 0(t1)
    sw s5, 4(t1)
    sw s4, 8(t1)
    sw s3, 12(t1)
    addi t1, t1, 16
    j .Lrv_sv2
__riscv_save_3:
__riscv_save_2:
__riscv_save_1:
__riscv_save_0:
    addi sp, sp, -16
    mv t1, sp
.Lrv_sv2:
    sw s2, 0(t1)
    sw s1, 4(t1)
    sw s0, 8(t1)
    sw ra, 12(t1)
    jr t0

__riscv_restore_12:
    lw s11, 12(sp)
    addi sp, sp, 16
__riscv_restore_11:
__riscv_restore_10:
__riscv_restore_9:
__riscv_restore_8:
    lw s10, 0(sp)
    lw s9, 4(sp)
    lw s8, 8(sp)
    lw s7, 12(sp)
    addi sp, sp, 16
__riscv_restore_7:
__riscv_restore_6:
__riscv_restore_5:
__riscv_restore_4:
    lw s6, 0(sp)
    lw s5, 4(sp)
    lw s4, 8(sp)
    lw s3, 12(sp)
    addi sp, sp, 16
__riscv_restore_3:
__riscv_restore_2:
__riscv_restore_1:
__riscv_restore_0:
    lw s2, 0(sp)
    lw s1, 4(sp)
    lw s0, 8(sp)
    lw ra, 12(sp)
    addi sp, sp, 16
    ret
