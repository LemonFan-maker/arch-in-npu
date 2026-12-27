#include <stdint.h>

__attribute__((section(".text.entry"), noinline))
uint32_t rv_test_dram_rw(uint32_t out_ptr, uint32_t in_ptr, uint32_t rv_stack_val, uint32_t sp_val)
{
    volatile uint32_t *out = (volatile uint32_t *)(uintptr_t)out_ptr;
    volatile uint32_t *in = (volatile uint32_t *)(uintptr_t)in_ptr;
    volatile uint8_t *out8 = (volatile uint8_t *)(uintptr_t)(out_ptr + 64U);
    volatile uint16_t *out16 = (volatile uint16_t *)(uintptr_t)(out_ptr + 80U);

    uint32_t v0 = in[0];
    uint32_t v1 = in[1];
    out[0] = 0x12345678U;
    out[1] = v0 + v1;
    out[2] = v0 * v1;
    out[3] = v0 / (v1 ? v1 : 1U);
    out[4] = v0 % (v1 ? v1 : 1U);
    out[5] = (uint32_t)((int32_t)v0 >> 3);
    out[6] = rv_stack_val;
    out[7] = sp_val;

    // byte and halfword store/load test
    out8[0] = 0xdeU;
    out8[1] = 0xadU;
    out8[2] = 0xbeU;
    out8[3] = 0xefU;
    out16[0] = 0xcafeU;
    out16[1] = 0xbabeU;
    out[8] = *(volatile uint32_t *)(uintptr_t)(out_ptr + 64U);
    out[9] = *(volatile uint32_t *)(uintptr_t)(out_ptr + 80U);
    out[10] = (uint32_t)(int32_t)(*(volatile int8_t *)(uintptr_t)(out_ptr + 64U));
    out[11] = (uint32_t)(*(volatile uint16_t *)(uintptr_t)(out_ptr + 80U));

    // test pc via auipc
    uint32_t pc_here;
    __asm__ volatile("auipc %0, 0" : "=r"(pc_here));
    out[12] = pc_here;
    return 0x55aa1234U;
}
