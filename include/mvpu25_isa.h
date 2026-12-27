#ifndef MVPU25_ISA_H
#define MVPU25_ISA_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define MVPU25_PKT32_TAG 0x3bU
#define MVPU25_PKT48_TAG 0x1fU
#define MVPU25_PKT64_TAG 0x3fU
#define MVPU25_PKT80_TAG 0x7fU

#define MVPU25_SLOT_S0 (1U << 0)
#define MVPU25_SLOT_S1 (1U << 1)
#define MVPU25_SLOT_S2 (1U << 2)
#define MVPU25_SLOT_S3 (1U << 3)
#define MVPU25_SLOT_ALL 0x0fU

#define MVPU25_PRED_NONE 0U
#define MVPU25_PRED_M1 1U
#define MVPU25_PRED_M2 2U
#define MVPU25_PRED_M3 3U

#define MVPU25_VREG_N0 24U
#define MVPU25_VREG_U0 32U
#define MVPU25_VREG_E0 64U
#define MVPU25_VREG_GRP_ID_X 80U
#define MVPU25_VREG_GRP_ID_Y 81U
#define MVPU25_VREG_GRP_ID_Z 82U
#define MVPU25_VREG_GRP_SIZE_X 83U
#define MVPU25_VREG_GRP_SIZE_Y 84U
#define MVPU25_VREG_GRP_SIZE_Z 85U
#define MVPU25_VREG_GLB_OFF_X 86U
#define MVPU25_VREG_GLB_OFF_Y 87U
#define MVPU25_VREG_GLB_OFF_Z 88U
#define MVPU25_VREG_L_ID_X 96U
#define MVPU25_VREG_L_ID_Y 97U
#define MVPU25_VREG_L_ID_Z 98U

#define MVPU25_UREG_E0 32U
#define MVPU25_UREG_GRP_ID_X 48U
#define MVPU25_UREG_GRP_ID_Y 49U
#define MVPU25_UREG_GRP_ID_Z 50U
#define MVPU25_UREG_GRP_SIZE_X 51U
#define MVPU25_UREG_GRP_SIZE_Y 52U
#define MVPU25_UREG_GRP_SIZE_Z 53U
#define MVPU25_UREG_GLB_OFF_X 54U
#define MVPU25_UREG_GLB_OFF_Y 55U
#define MVPU25_UREG_GLB_OFF_Z 56U
#define MVPU25_UREG_ARG_BASE 57U
#define MVPU25_UREG_CM_BASE 58U
#define MVPU25_UREG_LM_BASE 59U
#define MVPU25_UREG_PM_BASE 60U
#define MVPU25_UREG_RV_STACK 61U
#define MVPU25_UREG_PKT_PC 62U
#define MVPU25_UREG_GCC 63U

struct mvpu25_pkt_info {
    uint16_t hdr;
    uint32_t total_bytes;
    uint8_t slot_w[4];
    uint32_t slot_raw[4];
    int is_pkt;
};

int mvpu25_decode_pkt(const uint8_t *buf, size_t len, struct mvpu25_pkt_info *out);
uint16_t mvpu25_encode_pkt_hdr(const uint8_t slot_w[4], uint32_t *out_total_bytes);

void mvpu25_disasm_slot(int slot, uint8_t width, uint32_t raw, char *out, size_t out_sz);
void mvpu25_disasm_rv(uint8_t width, uint32_t raw, uint32_t pc, char *out, size_t out_sz);
void mvpu25_disasm_buf(const uint8_t *buf, size_t len, FILE *fp);

int mvpu25_assemble(const char *src, uint8_t *out, size_t cap, size_t *out_len, char *err, size_t err_sz);

#endif
