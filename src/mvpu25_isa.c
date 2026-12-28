#include "mvpu25_isa.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
    p[2] = (uint8_t)((v >> 16) & 0xffU);
    p[3] = (uint8_t)((v >> 24) & 0xffU);
}

struct asm_sym {
    char name[64];
    uint32_t addr;
};

struct asm_inst {
    uint32_t word;
    uint8_t width;
    uint8_t slot_mask;
    int is_rv;
    char branch_target[64];
    uint8_t branch_kind; // 1=B, 2=J
};

static char *trim_ws(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    size_t l = strlen(s);
    while (l > 0 && isspace((unsigned char)s[l - 1])) s[--l] = '\0';
    return s;
}

static int parse_int(const char *s, int32_t *out)
{
    char *end = NULL;
    long v = strtol(s, &end, 0);
    if (!end || end == s || *end != '\0')
        return -1;
    *out = (int32_t)v;
    return 0;
}

static int parse_ureg(const char *s, uint32_t *out)
{
    if (!strcmp(s, "grp_id_x")) { *out = MVPU25_UREG_GRP_ID_X; return 0; }
    if (!strcmp(s, "grp_id_y")) { *out = MVPU25_UREG_GRP_ID_Y; return 0; }
    if (!strcmp(s, "grp_id_z")) { *out = MVPU25_UREG_GRP_ID_Z; return 0; }
    if (!strcmp(s, "grp_size_x")) { *out = MVPU25_UREG_GRP_SIZE_X; return 0; }
    if (!strcmp(s, "grp_size_y")) { *out = MVPU25_UREG_GRP_SIZE_Y; return 0; }
    if (!strcmp(s, "grp_size_z")) { *out = MVPU25_UREG_GRP_SIZE_Z; return 0; }
    if (!strcmp(s, "glb_off_x")) { *out = MVPU25_UREG_GLB_OFF_X; return 0; }
    if (!strcmp(s, "glb_off_y")) { *out = MVPU25_UREG_GLB_OFF_Y; return 0; }
    if (!strcmp(s, "glb_off_z")) { *out = MVPU25_UREG_GLB_OFF_Z; return 0; }
    if (!strcmp(s, "arg_base")) { *out = MVPU25_UREG_ARG_BASE; return 0; }
    if (!strcmp(s, "cm_base")) { *out = MVPU25_UREG_CM_BASE; return 0; }
    if (!strcmp(s, "lm_base")) { *out = MVPU25_UREG_LM_BASE; return 0; }
    if (!strcmp(s, "pm_base")) { *out = MVPU25_UREG_PM_BASE; return 0; }
    if (!strcmp(s, "rv_stack")) { *out = MVPU25_UREG_RV_STACK; return 0; }
    if (!strcmp(s, "pkt_pc")) { *out = MVPU25_UREG_PKT_PC; return 0; }
    if (!strcmp(s, "gcc")) { *out = MVPU25_UREG_GCC; return 0; }
    if (s[0] == 'u' && isdigit((unsigned char)s[1])) {
        int32_t n;
        if (parse_int(s + 1, &n) == 0 && n >= 0 && n <= 31) { *out = (uint32_t)n; return 0; }
    }
    if (s[0] == 'e' && isdigit((unsigned char)s[1])) {
        int32_t n;
        if (parse_int(s + 1, &n) == 0 && n >= 0 && n <= 15) { *out = 32U + (uint32_t)n; return 0; }
    }
    return -1;
}

static int parse_vreg(const char *s, uint32_t *out)
{
    if (!strcmp(s, "grp_id_x")) { *out = MVPU25_VREG_GRP_ID_X; return 0; }
    if (!strcmp(s, "grp_id_y")) { *out = MVPU25_VREG_GRP_ID_Y; return 0; }
    if (!strcmp(s, "grp_id_z")) { *out = MVPU25_VREG_GRP_ID_Z; return 0; }
    if (!strcmp(s, "grp_size_x")) { *out = MVPU25_VREG_GRP_SIZE_X; return 0; }
    if (!strcmp(s, "grp_size_y")) { *out = MVPU25_VREG_GRP_SIZE_Y; return 0; }
    if (!strcmp(s, "grp_size_z")) { *out = MVPU25_VREG_GRP_SIZE_Z; return 0; }
    if (!strcmp(s, "glb_off_x")) { *out = MVPU25_VREG_GLB_OFF_X; return 0; }
    if (!strcmp(s, "glb_off_y")) { *out = MVPU25_VREG_GLB_OFF_Y; return 0; }
    if (!strcmp(s, "glb_off_z")) { *out = MVPU25_VREG_GLB_OFF_Z; return 0; }
    if (!strcmp(s, "l_id_x")) { *out = MVPU25_VREG_L_ID_X; return 0; }
    if (!strcmp(s, "l_id_y")) { *out = MVPU25_VREG_L_ID_Y; return 0; }
    if (!strcmp(s, "l_id_z")) { *out = MVPU25_VREG_L_ID_Z; return 0; }
    if (s[0] == 'v' && isdigit((unsigned char)s[1])) {
        char tmp[16];
        strncpy(tmp, s + 1, sizeof(tmp) - 1);
        tmp[sizeof(tmp) - 1] = '\0';
        char *col = strchr(tmp, ':');
        if (col) *col = '\0';
        int32_t n;
        if (parse_int(tmp, &n) == 0 && n >= 0 && n <= 23) { *out = (uint32_t)n; return 0; }
    }
    if (s[0] == 'n' && isdigit((unsigned char)s[1])) {
        char tmp[16];
        strncpy(tmp, s + 1, sizeof(tmp) - 1);
        tmp[sizeof(tmp) - 1] = '\0';
        char *col = strchr(tmp, ':');
        if (col) *col = '\0';
        int32_t n;
        if (parse_int(tmp, &n) == 0 && n >= 0 && n <= 3) { *out = 24U + (uint32_t)n; return 0; }
    }
    if (s[0] == 'u' && isdigit((unsigned char)s[1])) {
        int32_t n;
        if (parse_int(s + 1, &n) == 0 && n >= 0 && n <= 31) { *out = 32U + (uint32_t)n; return 0; }
    }
    if (s[0] == 'e' && isdigit((unsigned char)s[1])) {
        int32_t n;
        if (parse_int(s + 1, &n) == 0 && n >= 0 && n <= 15) { *out = 64U + (uint32_t)n; return 0; }
    }
    return -1;
}

static int parse_mreg(const char *s, uint32_t *out)
{
    if (s[0] == 'm' && isdigit((unsigned char)s[1])) {
        int32_t n;
        if (parse_int(s + 1, &n) == 0 && n >= 0 && n <= 15) { *out = (uint32_t)n; return 0; }
    }
    return -1;
}

static int parse_rvreg(const char *s, uint32_t *out)
{
    if (!strcmp(s, "zero")) { *out = 0; return 0; }
    if (!strcmp(s, "ra")) { *out = 1; return 0; }
    if (!strcmp(s, "sp")) { *out = 2; return 0; }
    if (s[0] == 'x' && isdigit((unsigned char)s[1])) {
        int32_t n;
        if (parse_int(s + 1, &n) == 0 && n >= 0 && n <= 31) { *out = (uint32_t)n; return 0; }
    }
    if (s[0] == 'a' && isdigit((unsigned char)s[1])) {
        int32_t n;
        if (parse_int(s + 1, &n) == 0 && n >= 0 && n <= 7) { *out = 10U + (uint32_t)n; return 0; }
    }
    if (s[0] == 't' && isdigit((unsigned char)s[1])) {
        int32_t n;
        if (parse_int(s + 1, &n) == 0 && n >= 0 && n <= 2) { *out = 5U + (uint32_t)n; return 0; }
        if (parse_int(s + 1, &n) == 0 && n >= 3 && n <= 6) { *out = 25U + (uint32_t)n; return 0; }
    }
    return -1;
}

static int parse_mem_arg(const char *s, char *base_out, size_t bsz, char *idx_out, size_t isz, int *scaled, int *is_arg)
{
    *scaled = 0;
    *is_arg = 0;
    char tmp[128];
    strncpy(tmp, s, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';
    char *dot = strstr(tmp, ".arg");
    if (dot) {
        *is_arg = 1;
        *dot = '\0';
    }
    char *lb = strchr(tmp, '[');
    char *rb = strchr(tmp, ']');
    if (!lb || !rb || rb <= lb)
        return -1;
    *rb = '\0';
    char *inner = trim_ws(lb + 1);
    char *plus = strchr(inner, '+');
    if (!plus) {
        strncpy(base_out, inner, bsz - 1);
        base_out[bsz - 1] = '\0';
        strncpy(idx_out, "0", isz - 1);
        idx_out[isz - 1] = '\0';
        return 0;
    }
    *plus = '\0';
    char *b = trim_ws(inner);
    char *ix = trim_ws(plus + 1);
    char *mul = strstr(ix, "*4");
    if (!mul) mul = strstr(ix, "*2");
    if (!mul) mul = strstr(ix, "*1");
    if (mul) {
        *scaled = 1;
        *mul = '\0';
        ix = trim_ws(ix);
    }
    strncpy(base_out, b, bsz - 1);
    base_out[bsz - 1] = '\0';
    strncpy(idx_out, ix, isz - 1);
    idx_out[isz - 1] = '\0';
    return 0;
}

static int tokenize_inst(const char *src, char *mnem, size_t msz, char args[6][64], int *nargs, uint32_t *pred_out)
{
    char buf[256];
    strncpy(buf, src, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    *pred_out = 0;
    *nargs = 0;

    char *p = trim_ws(buf);
    if (!*p)
        return 0;

    // trailing predicate
    char *at = strrchr(p, '@');
    if (at) {
        char *ps = trim_ws(at + 1);
        if (!strcmp(ps, "m1")) *pred_out = 1;
        else if (!strcmp(ps, "m2")) *pred_out = 2;
        else if (!strcmp(ps, "m3")) *pred_out = 3;
        else if (!strcmp(ps, "none")) *pred_out = 0;
        else return -1;
        *at = '\0';
        p = trim_ws(p);
    }

    char *sp = p;
    while (*sp && !isspace((unsigned char)*sp)) sp++;
    size_t ml = (size_t)(sp - p);
    if (ml >= msz) ml = msz - 1;
    memcpy(mnem, p, ml);
    mnem[ml] = '\0';

    p = trim_ws(sp);
    while (*p && *nargs < 6) {
        int in_brk = 0;
        char *start = p;
        while (*p) {
            if (*p == '[') in_brk++;
            else if (*p == ']') in_brk--;
            else if (*p == ',' && in_brk == 0) break;
            p++;
        }
        char saved = *p;
        *p = '\0';
        char *tok = trim_ws(start);
        strncpy(args[*nargs], tok, 63);
        args[*nargs][63] = '\0';
        (*nargs)++;
        if (saved == ',')
            p = trim_ws(p + 1);
    }
    return 1;
}

static int encode_single_inst(const char *line, struct asm_inst *out, char *err, size_t err_sz)
{
    char mn[48], args[6][64];
    int na = 0;
    uint32_t pr = 0;
    memset(out, 0, sizeof(*out));

    int tr = tokenize_inst(line, mn, sizeof(mn), args, &na, &pr);
    if (tr <= 0) {
        snprintf(err, err_sz, "bad syntax: %s", line);
        return -1;
    }

    uint32_t pbits = (pr & 3U) << 25;
    uint32_t r0 = 0, r1 = 0, r2 = 0;
    int32_t imm = 0;

    if (!strcmp(mn, ".word") && na == 1 && parse_int(args[0], &imm) == 0) {
        out->word = (uint32_t)imm;
        out->width = 4;
        out->is_rv = 1;
        return 0;
    }
    if (!strcmp(mn, ".half") && na == 1 && parse_int(args[0], &imm) == 0) {
        out->word = (uint32_t)imm & 0xffffU;
        out->width = 2;
        out->is_rv = 1;
        return 0;
    }

    // RV32 control flow
    if (!strcmp(mn, "rv.ret")) {
        out->word = 0x00008067U;
        out->width = 4;
        out->is_rv = 1;
        return 0;
    }
    if (!strcmp(mn, "rv.nop")) {
        out->word = 0x00000013U;
        out->width = 4;
        out->is_rv = 1;
        return 0;
    }
    if (!strcmp(mn, "rv.addi") && na == 3 && parse_rvreg(args[0], &r0) == 0 &&
        parse_rvreg(args[1], &r1) == 0 && parse_int(args[2], &imm) == 0) {
        out->word = 0x13U | (r0 << 7) | (r1 << 15) | (((uint32_t)imm & 0xfffU) << 20);
        out->width = 4;
        out->is_rv = 1;
        return 0;
    }
    if ((!strcmp(mn, "rv.add") || !strcmp(mn, "rv.sub")) && na == 3 &&
        parse_rvreg(args[0], &r0) == 0 && parse_rvreg(args[1], &r1) == 0 && parse_rvreg(args[2], &r2) == 0) {
        uint32_t f7 = !strcmp(mn, "rv.sub") ? 0x20U : 0x00U;
        out->word = 0x33U | (r0 << 7) | (r1 << 15) | (r2 << 20) | (f7 << 25);
        out->width = 4;
        out->is_rv = 1;
        return 0;
    }
    if (!strcmp(mn, "rv.lui") && na == 2 && parse_rvreg(args[0], &r0) == 0 && parse_int(args[1], &imm) == 0) {
        out->word = 0x37U | (r0 << 7) | ((uint32_t)imm << 12);
        out->width = 4;
        out->is_rv = 1;
        return 0;
    }
    if ((!strcmp(mn, "rv.beq") || !strcmp(mn, "rv.bne") || !strcmp(mn, "rv.blt") ||
        !strcmp(mn, "rv.bge") || !strcmp(mn, "rv.bltu") || !strcmp(mn, "rv.bgeu")) &&
        na == 3 && parse_rvreg(args[0], &r1) == 0 && parse_rvreg(args[1], &r2) == 0) {
        uint32_t f3 = 0;
        if (!strcmp(mn, "rv.bne")) f3 = 1;
        else if (!strcmp(mn, "rv.blt")) f3 = 4;
        else if (!strcmp(mn, "rv.bge")) f3 = 5;
        else if (!strcmp(mn, "rv.bltu")) f3 = 6;
        else if (!strcmp(mn, "rv.bgeu")) f3 = 7;
        out->word = 0x63U | (f3 << 12) | (r1 << 15) | (r2 << 20);
        out->width = 4;
        out->is_rv = 1;
        out->branch_kind = 1;
        snprintf(out->branch_target, sizeof(out->branch_target), "%s", args[2]);
        return 0;
    }
    if (!strcmp(mn, "rv.u2x") && na == 2 && parse_rvreg(args[0], &r0) == 0 && parse_ureg(args[1], &r1) == 0) {
        out->word = 0x18005013U | (r0 << 7) | ((r1 & 0x3fU) << 20);
        out->width = 4;
        out->is_rv = 1;
        return 0;
    }
    if (!strcmp(mn, "rv.do") && na == 2 && parse_rvreg(args[0], &r1) == 0) {
        out->word = 0x00003063U | (r1 << 15);
        out->width = 4;
        out->is_rv = 1;
        out->branch_kind = 1;
        snprintf(out->branch_target, sizeof(out->branch_target), "%s", args[1]);
        return 0;
    }
    if (!strcmp(mn, "rv.jal") && na == 2 && parse_rvreg(args[0], &r0) == 0) {
        out->word = 0x6fU | (r0 << 7);
        out->width = 4;
        out->is_rv = 1;
        out->branch_kind = 2;
        snprintf(out->branch_target, sizeof(out->branch_target), "%s", args[1]);
        return 0;
    }

    // uniform ops
    out->width = 4;
    if (!strcmp(mn, "u.eop")) {
        out->word = 0xd8c00000U;
        out->slot_mask = MVPU25_SLOT_S0;
        return 0;
    }
    if (!strcmp(mn, "u.barrier")) {
        int32_t mask = 0;
        if (na == 1 && parse_int(args[0], &mask) < 0) return -1;
        out->word = 0xd8800000U | pbits | ((uint32_t)mask & 0x3efU);
        out->slot_mask = MVPU25_SLOT_S0;
        return 0;
    }
    if ((!strcmp(mn, "u.movi") || !strcmp(mn, "u.movhi")) && na == 2 &&
        parse_ureg(args[0], &r0) == 0 && parse_int(args[1], &imm) == 0) {
        uint32_t base = !strcmp(mn, "u.movhi") ? 0xd0020000U : 0xd0000000U;
        out->word = base | pbits | ((r0 & 0x3fU) << 19) | ((uint32_t)imm & 0xffffU);
        out->slot_mask = MVPU25_SLOT_ALL;
        return 0;
    }
    if (!strcmp(mn, "u.mov") && na == 2 && parse_ureg(args[0], &r0) == 0 && parse_ureg(args[1], &r1) == 0) {
        out->word = 0xe9020000U | pbits | ((r0 & 0x1fU) << 19) | (((r0 >> 5) & 1U) << 6) | (r1 & 0x3fU);
        out->slot_mask = MVPU25_SLOT_ALL;
        return 0;
    }
    if (!strcmp(mn, "u.addi") && na == 3 && parse_ureg(args[0], &r0) == 0 &&
        parse_ureg(args[1], &r1) == 0 && parse_int(args[2], &imm) == 0) {
        out->word = 0xe8000000U | pbits | ((r0 & 0x1fU) << 19) | (((r0 >> 5) & 1U) << 6) |
            (r1 & 0x3fU) | (((uint32_t)imm & 0xfffU) << 7);
        out->slot_mask = MVPU25_SLOT_ALL;
        return 0;
    }
    if (!strcmp(mn, "u.mul") && na == 3 && parse_ureg(args[0], &r0) == 0 &&
        parse_ureg(args[1], &r1) == 0 && parse_ureg(args[2], &r2) == 0) {
        out->word = 0xe9000000U | pbits | ((r0 & 0x1fU) << 19) | (r1 & 0x3fU) | ((r2 & 0x3fU) << 7);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1;
        return 0;
    }
    if ((!strcmp(mn, "u.add") || !strcmp(mn, "u.sub")) && na == 3 &&
        parse_ureg(args[0], &r0) == 0 && parse_ureg(args[1], &r1) == 0 && parse_ureg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "u.add") ? 0xe9002000U : 0xe9004000U;
        out->word = base | pbits | ((r0 & 0x1fU) << 19) | (((r0 >> 5) & 1U) << 6) |
            (r1 & 0x3fU) | ((r2 & 0x3fU) << 7);
        out->slot_mask = MVPU25_SLOT_ALL;
        return 0;
    }
    if ((!strcmp(mn, "u.and") || !strcmp(mn, "u.or") || !strcmp(mn, "u.xor")) && na == 3 &&
        parse_ureg(args[0], &r0) == 0 && parse_ureg(args[1], &r1) == 0 && parse_ureg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "u.and") ? 0xe9027000U : (!strcmp(mn, "u.or") ? 0xe9029000U : 0xe902a000U);
        out->word = base | pbits | ((r0 & 0x1fU) << 19) | (r1 & 0x3fU) | ((r2 & 0x1fU) << 7);
        out->slot_mask = MVPU25_SLOT_ALL;
        return 0;
    }
    if ((!strcmp(mn, "u.shli") || !strcmp(mn, "u.shri")) && na == 3 &&
        parse_ureg(args[0], &r0) == 0 && parse_ureg(args[1], &r1) == 0 && parse_int(args[2], &imm) == 0) {
        uint32_t base = !strcmp(mn, "u.shli") ? 0xe902d000U : 0xe902b000U;
        out->word = base | pbits | ((r0 & 0x1fU) << 19) | (r1 & 0x3fU) | (((uint32_t)imm & 0x1fU) << 7);
        out->slot_mask = MVPU25_SLOT_ALL;
        return 0;
    }
    if ((!strcmp(mn, "u.ld1") || !strcmp(mn, "u.ld4") || !strcmp(mn, "u.st1")) && na == 2 &&
        parse_ureg(args[0], &r0) == 0) {
        char bstr[32], istr[32];
        int scaled = 0, is_arg = 0;
        if (parse_mem_arg(args[1], bstr, sizeof(bstr), istr, sizeof(istr), &scaled, &is_arg) == 0 &&
            parse_ureg(bstr, &r1) == 0 && parse_int(istr, &imm) == 0) {
            uint32_t base = !strcmp(mn, "u.ld1") ? 0xf1000000U :
                (!strcmp(mn, "u.ld4") ? 0xf1001000U : 0xf1040000U);
            if (r1 == MVPU25_UREG_ARG_BASE)
                is_arg = 1;
            uint32_t im7 = (uint32_t)imm & 0x7fU;
            out->word = base | pbits | ((r0 & 0x1fU) << 19) | (r1 & 0x3fU) |
                ((uint32_t)is_arg << 6) | ((im7 & 3U) << 14) | (((im7 >> 2) & 0x1fU) << 7);
            out->slot_mask = MVPU25_SLOT_S2 | MVPU25_SLOT_S3;
            return 0;
        }
    }

    // vec16 ops
    if (!strcmp(mn, "v.mov") && na == 2 && parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0) {
        out->word = 0x00400000U | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1 | MVPU25_SLOT_S2;
        return 0;
    }
    if (!strcmp(mn, "v.movi") && na == 2 && parse_vreg(args[0], &r0) == 0 && parse_int(args[1], &imm) == 0) {
        out->word = 0x01600000U | pbits | ((r0 & 0x1fU) << 16) | ((uint32_t)imm & 0xffffU);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1 | MVPU25_SLOT_S2;
        return 0;
    }
    if (!strcmp(mn, "v.mov32") && na == 2 && parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0) {
        out->word = 0x00800000U | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if ((!strcmp(mn, "v.add.s") || !strcmp(mn, "v.sub.s")) && na == 3 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "v.add.s") ? 0x18002000U : 0x21002000U;
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1 | MVPU25_SLOT_S2;
        return 0;
    }
    if (!strcmp(mn, "v.mul.s") && na == 3 && parse_vreg(args[0], &r0) == 0 &&
        parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        out->word = 0x09000000U | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1;
        return 0;
    }
    if ((!strcmp(mn, "v.and") || !strcmp(mn, "v.or") || !strcmp(mn, "v.xor")) && na == 3 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "v.and") ? 0x71208080U : (!strcmp(mn, "v.or") ? 0x7120a080U : 0x7120c080U);
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1 | MVPU25_SLOT_S2;
        return 0;
    }
    if (!strcmp(mn, "v.cmov") && na == 4 && parse_vreg(args[0], &r0) == 0 &&
        parse_mreg(args[1], &r2) == 0 && parse_vreg(args[2], &r1) == 0) {
        uint32_t s1 = 0;
        if (parse_vreg(args[3], &s1) == 0) {
            out->word = 0x70000080U | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) |
                ((s1 & 0x1fU) << 8) | ((r2 & 7U) << 13) | (((r2 >> 3) & 1U) << 21);
            out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1;
            return 0;
        }
    }
    if ((!strcmp(mn, "v.prom.s2i") || !strcmp(mn, "v.prom.s2i.u")) && na == 2 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0) {
        uint32_t mode = !strcmp(mn, "v.prom.s2i.u") ? 0x4000U : 0x0000U;
        out->word = 0x80200000U | mode | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x1fU);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1;
        return 0;
    }
    if (!strcmp(mn, "v.cmp.eq.s") && na == 3 && parse_mreg(args[0], &r0) == 0 &&
        parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        out->word = 0x70d00000U | pbits | ((r0 & 0xfU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S2;
        return 0;
    }

    // slot-2 int32 alu
    if ((!strcmp(mn, "v.add.i") || !strcmp(mn, "v.sub.i") || !strcmp(mn, "v.mul.i")) && na == 3 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "v.add.i") ? 0x08000000U :
            (!strcmp(mn, "v.sub.i") ? 0x21400000U : 0xa1808000U);
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if (!strcmp(mn, "v.addi.i") && na == 3 && parse_vreg(args[0], &r0) == 0 &&
        parse_vreg(args[1], &r1) == 0 && parse_int(args[2], &imm) == 0) {
        out->word = 0x09002000U | pbits | ((r0 & 0x1fU) << 16) | ((r1 & 0x1fU) << 8) | ((uint32_t)imm & 0xffU);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if ((!strcmp(mn, "v.shli.i") || !strcmp(mn, "v.shri.ui") || !strcmp(mn, "v.ashri.i")) && na == 3 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_int(args[2], &imm) == 0) {
        uint32_t base = !strcmp(mn, "v.shli.i") ? 0x89c08040U :
            (!strcmp(mn, "v.shri.ui") ? 0x89c08020U : 0x89c08000U);
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | ((r1 & 0x1fU) << 8) | ((uint32_t)imm & 0x1fU);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if ((!strcmp(mn, "v.cmp.gt.i") || !strcmp(mn, "v.cmp.lt.i")) && na == 3 &&
        parse_mreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "v.cmp.gt.i") ? 0x88a00080U : 0x88800080U;
        out->word = base | pbits | ((r0 & 0xfU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }

    // slot-2 fp32 ops
    if ((!strcmp(mn, "v.fadd") || !strcmp(mn, "v.fsub") || !strcmp(mn, "v.fmul") || !strcmp(mn, "v.ffma")) &&
        na == 3 && parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = 0x78e00080U;
        if (!strcmp(mn, "v.fsub")) base = 0x78e04080U;
        else if (!strcmp(mn, "v.fmul")) base = 0x78e08080U;
        else if (!strcmp(mn, "v.ffma")) base = 0x78e0c080U;
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if ((!strcmp(mn, "v.fmin") || !strcmp(mn, "v.fmax")) && na == 3 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "v.fmax") ? 0x79a000c0U : 0x79a00080U;
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x3fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if ((!strcmp(mn, "v.exp2") || !strcmp(mn, "v.rcp") ||
        !strcmp(mn, "v.frexp.man") || !strcmp(mn, "v.frexp.exp")) &&
        na == 2 && parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0) {
        uint32_t base = 0x78a00100U;
        if (!strcmp(mn, "v.rcp")) base = 0x78a00500U;
        else if (!strcmp(mn, "v.frexp.man")) base = 0x79a08080U;
        else if (!strcmp(mn, "v.frexp.exp")) base = 0x79a04080U;
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if (!strcmp(mn, "v.ldexp") && na == 3 && parse_vreg(args[0], &r0) == 0 &&
        parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        out->word = 0x79a0c080U | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if ((!strcmp(mn, "v.cvt.i2f") || !strcmp(mn, "v.cvt.f2i")) && na == 2 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0) {
        uint32_t base = !strcmp(mn, "v.cvt.i2f") ? 0x78a03280U : 0x78a01280U;
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x1fU);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if ((!strcmp(mn, "v.cvt.h2f") || !strcmp(mn, "v.cvt.f2h")) && na == 2 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0) {
        uint32_t base = !strcmp(mn, "v.cvt.h2f") ? 0x78a0a000U : 0x78a05000U;
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x1fU);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if ((!strcmp(mn, "v.fadd.h") || !strcmp(mn, "v.fsub.h") || !strcmp(mn, "v.fmul.h")) &&
        na == 3 && parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "v.fadd.h") ? 0xb8000000U : (!strcmp(mn, "v.fsub.h") ? 0xb8000080U : 0x78e08000U);
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1;
        return 0;
    }
    if ((!strcmp(mn, "v.fmin.h") || !strcmp(mn, "v.fmax.h")) && na == 3 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "v.fmax.h") ? 0x79a00040U : 0x79a00000U;
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x3fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S0;
        return 0;
    }
    if (!strcmp(mn, "v.pack.c") && na == 3 && parse_vreg(args[0], &r0) == 0 &&
        parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        out->word = 0x7040c000U | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1;
        return 0;
    }
    if (!strcmp(mn, "v.unpack.c") && na == 2 && parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0) {
        out->word = 0x70408000U | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x7fU);
        out->slot_mask = MVPU25_SLOT_S0 | MVPU25_SLOT_S1;
        return 0;
    }
    if ((!strcmp(mn, "v.shli.u16") || !strcmp(mn, "v.shri.u16") || !strcmp(mn, "v.ashri.s16")) && na == 3 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_int(args[2], &imm) == 0) {
        uint32_t base = !strcmp(mn, "v.shli.u16") ? 0x88808000U :
            (!strcmp(mn, "v.shri.u16") ? 0x88408000U : 0x88008000U);
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | ((r1 & 0x1fU) << 8) | ((uint32_t)imm & 0xfU);
        out->slot_mask = MVPU25_SLOT_S0;
        return 0;
    }
    if ((!strcmp(mn, "v.shri.u8") || !strcmp(mn, "v.ashri.s8")) && na == 3 &&
        parse_vreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_int(args[2], &imm) == 0) {
        uint32_t base = !strcmp(mn, "v.shri.u8") ? 0x88400000U : 0x88000000U;
        out->word = base | pbits | ((r0 & 0x1fU) << 16) | ((r1 & 0x1fU) << 8) | ((uint32_t)imm & 0x3fU);
        out->slot_mask = MVPU25_SLOT_S0;
        return 0;
    }
    if (!strcmp(mn, "v.movi32") && na == 2 && parse_vreg(args[0], &r0) == 0 && parse_int(args[1], &imm) == 0) {
        out->word = 0x01a00000U | pbits | ((r0 & 0x1fU) << 16) | ((uint32_t)imm & 0xffffU);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }
    if (!strncmp(mn, "v.red.", 6) && na == 2 && parse_ureg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0) {
        uint32_t base = 0, mod = 0;
        if (!strncmp(mn, "v.red.sum", 9)) base = 0x71a07000U;
        else if (!strncmp(mn, "v.red.max", 9)) base = 0x71a06800U;
        else if (!strncmp(mn, "v.red.min", 9)) base = 0x71a06000U;
        else if (!strncmp(mn, "v.red.and", 9)) base = 0x71a07800U;
        else if (!strncmp(mn, "v.red.or", 8)) base = 0x71c00000U;
        else if (!strncmp(mn, "v.red.xor", 9)) base = 0x71c00800U;
        if (base) {
            if (strstr(mn, ".s16")) mod = (1U << 15) | (1U << 7);
            else if (strstr(mn, ".u16")) mod = (1U << 15);
            else if (strstr(mn, ".s8")) mod = (1U << 7);
            out->word = base | mod | pbits | ((r0 & 0x1fU) << 16) | (r1 & 0x1fU);
            out->slot_mask = MVPU25_SLOT_S2;
            return 0;
        }
    }
    if ((!strcmp(mn, "v.fcmp.lt") || !strcmp(mn, "v.fcmp.gt")) && na == 3 &&
        parse_mreg(args[0], &r0) == 0 && parse_vreg(args[1], &r1) == 0 && parse_vreg(args[2], &r2) == 0) {
        uint32_t base = !strcmp(mn, "v.fcmp.gt") ? 0x79900080U : 0x79800080U;
        out->word = base | pbits | ((r0 & 0xfU) << 16) | (r1 & 0x7fU) | ((r2 & 0x1fU) << 8);
        out->slot_mask = MVPU25_SLOT_S2;
        return 0;
    }

    // 1d burst
    if ((!strncmp(mn, "v.ld1d.", 7) || !strncmp(mn, "v.st1d.", 7) ||
        !strncmp(mn, "v.ld1di.", 8) || !strncmp(mn, "v.st1di.", 8)) && na == 2 && parse_vreg(args[0], &r0) == 0) {
        int is_st = (mn[2] == 's');
        int is_imm = (mn[6] == 'i');
        uint32_t fmt = 0;
        if (strstr(mn, ".u16") || strstr(mn, ".s16") || strstr(mn, ".f16")) fmt = 1U;
        else if (strstr(mn, ".u8") || strstr(mn, ".s8")) fmt = 2U;
        char bstr[32], istr[32];
        int scaled = 0, is_arg = 0;
        if (parse_mem_arg(args[1], bstr, sizeof(bstr), istr, sizeof(istr), &scaled, &is_arg) == 0 &&
            parse_ureg(bstr, &r1) == 0) {
            if (is_imm && parse_int(istr, &imm) == 0) {
                uint32_t base = is_st ? 0x29000000U : 0x91000000U;
                out->word = base | pbits | (fmt << 22) | ((r0 & 0x1fU) << 17) |
                    (r1 & 0x3fU) | (((uint32_t)imm & 0xffU) << 7);
                out->slot_mask = is_st ? (MVPU25_SLOT_S2 | MVPU25_SLOT_S3) : (MVPU25_SLOT_S1 | MVPU25_SLOT_S2 | MVPU25_SLOT_S3);
                return 0;
            } else if (!is_imm && parse_ureg(istr, &r2) == 0) {
                uint32_t base = is_st ? 0x28000000U : 0x90000000U;
                out->word = base | pbits | (fmt << 22) | ((r0 & 0x1fU) << 17) |
                    (r1 & 0x3fU) | ((r2 & 0x1fU) << 7) | ((uint32_t)scaled << 12);
                out->slot_mask = is_st ? (MVPU25_SLOT_S2 | MVPU25_SLOT_S3) : (MVPU25_SLOT_S1 | MVPU25_SLOT_S2 | MVPU25_SLOT_S3);
                return 0;
            }
        }
    }

    // gather/scatter ld/st
    if ((!strcmp(mn, "v.ld32") || !strcmp(mn, "v.st32") || !strcmp(mn, "v.ld16") ||
        !strcmp(mn, "v.st16") || !strcmp(mn, "v.ld8") || !strcmp(mn, "v.st8")) &&
        na == 2 && parse_vreg(args[0], &r0) == 0) {
        int is_st = (mn[2] == 's');
        uint32_t fmt = (!strcmp(mn + 4, "16")) ? 1U : ((!strcmp(mn + 4, "8")) ? 2U : 0U);
        char bstr[32], istr[32];
        int scaled = 0, is_arg = 0;
        if (parse_mem_arg(args[1], bstr, sizeof(bstr), istr, sizeof(istr), &scaled, &is_arg) == 0 &&
            parse_vreg(bstr, &r1) == 0 && parse_vreg(istr, &r2) == 0) {
            uint32_t base = is_st ? 0x40000000U : 0x38000000U;
            out->word = base | pbits | (fmt << 22) | ((r0 & 0x1fU) << 17) | (r1 & 0x7fU) |
                ((r2 & 0x1fU) << 7) | ((uint32_t)scaled << 12);
            out->slot_mask = MVPU25_SLOT_S2;
            return 0;
        }
    }
    if ((!strcmp(mn, "v.ld32i") || !strcmp(mn, "v.st32i") || !strcmp(mn, "v.ld16i") ||
        !strcmp(mn, "v.st16i") || !strcmp(mn, "v.ld8i") || !strcmp(mn, "v.st8i")) &&
        na == 2 && parse_vreg(args[0], &r0) == 0) {
        int is_st = (mn[2] == 's');
        uint32_t fmt = (mn[4] == '1') ? 1U : ((mn[4] == '8') ? 2U : 0U);
        char bstr[32], istr[32];
        int scaled = 0, is_arg = 0;
        if (parse_mem_arg(args[1], bstr, sizeof(bstr), istr, sizeof(istr), &scaled, &is_arg) == 0 &&
            parse_vreg(bstr, &r1) == 0 && parse_int(istr, &imm) == 0) {
            uint32_t base = is_st ? 0x41000000U : 0x39000000U;
            out->word = base | pbits | (fmt << 22) | ((r0 & 0x1fU) << 17) | (r1 & 0x7fU) |
                (((uint32_t)imm & 0xffU) << 7);
            out->slot_mask = MVPU25_SLOT_S2;
            return 0;
        }
    }

    snprintf(err, err_sz, "unknown or malformed instruction: %s", line);
    return -1;
}

static int assign_slots(const struct asm_inst *insts, int n, int idx, uint8_t used, int out_map[4])
{
    if (idx == n)
        return 1;
    // slot order
    for (int s = 0; s < 4; s++) {
        if ((used & (1U << s)) || !(insts[idx].slot_mask & (1U << s)))
            continue;
        out_map[idx] = s;
        if (assign_slots(insts, n, idx + 1, (uint8_t)(used | (1U << s)), out_map))
            return 1;
    }
    return 0;
}

struct asm_fixup {
    uint32_t pc;
    uint8_t kind;
    char target[64];
};

int mvpu25_assemble(const char *src, uint8_t *out, size_t cap, size_t *out_len, char *err, size_t err_sz)
{
    struct asm_sym syms[128];
    int n_syms = 0;
    struct asm_fixup fixups[128];
    int n_fix = 0;
    size_t pc = 0;
    int line_no = 0;
    const char *p = src;

    if (err && err_sz) err[0] = '\0';

    while (*p) {
        line_no++;
        const char *nl = strchr(p, '\n');
        size_t llen = nl ? (size_t)(nl - p) : strlen(p);
        char line[512];
        if (llen >= sizeof(line)) llen = sizeof(line) - 1;
        memcpy(line, p, llen);
        line[llen] = '\0';
        p = nl ? (nl + 1) : (p + llen);

        // strip // or # comments
        char *c1 = strstr(line, "//");
        if (c1) *c1 = '\0';
        char *c2 = strchr(line, '#');
        if (c2) *c2 = '\0';

        char *s = trim_ws(line);
        if (!*s)
            continue;

        // label definition
        char *lb = strchr(s, ':');
        char *brace = strchr(s, '{');
        if (lb && (!brace || lb < brace)) {
            int is_label = 1;
            for (char *q = s; q < lb; q++) {
                if (!isalnum((unsigned char)*q) && *q != '_') { is_label = 0; break; }
            }
            if (is_label && lb > s) {
                if (n_syms < 128) {
                    size_t nl_len = (size_t)(lb - s);
                    if (nl_len >= 63) nl_len = 63;
                    memcpy(syms[n_syms].name, s, nl_len);
                    syms[n_syms].name[nl_len] = '\0';
                    syms[n_syms].addr = (uint32_t)pc;
                    n_syms++;
                }
                s = trim_ws(lb + 1);
                if (!*s)
                    continue;
            }
        }

        // bundle or single
        struct asm_inst bundle[4];
        int nb = 0;
        if (s[0] == '{') {
            char *rb = strrchr(s, '}');
            if (!rb) {
                snprintf(err, err_sz, "line %d: missing '}'", line_no);
                return -1;
            }
            *rb = '\0';
            char *q = s + 1;
            while (*q) {
                char *semi = strchr(q, ';');
                if (semi) *semi = '\0';
                char *part = trim_ws(q);
                if (*part) {
                    if (nb >= 4) {
                        snprintf(err, err_sz, "line %d: >4 slots in VLIW bundle", line_no);
                        return -1;
                    }
                    if (encode_single_inst(part, &bundle[nb], err, err_sz) < 0)
                        return -1;
                    if (bundle[nb].is_rv) {
                        snprintf(err, err_sz, "line %d: RV inst cannot be inside MV bundle", line_no);
                        return -1;
                    }
                    nb++;
                }
                if (!semi) break;
                q = semi + 1;
            }
            if (nb == 0)
                continue;
        } else {
            if (encode_single_inst(s, &bundle[0], err, err_sz) < 0)
                return -1;
            nb = 1;
        }

        if (nb == 1 && bundle[0].is_rv) {
            if (pc + bundle[0].width > cap) {
                snprintf(err, err_sz, "output buffer overflow");
                return -1;
            }
            if (bundle[0].branch_kind && n_fix < 128) {
                fixups[n_fix].pc = (uint32_t)pc;
                fixups[n_fix].kind = bundle[0].branch_kind;
                snprintf(fixups[n_fix].target, sizeof(fixups[n_fix].target), "%s", bundle[0].branch_target);
                n_fix++;
            }
            if (bundle[0].width == 4) wr32(out + pc, bundle[0].word);
            else wr16(out + pc, (uint16_t)bundle[0].word);
            pc += bundle[0].width;
        } else {
            int smap[4] = { 0 };
            if (!assign_slots(bundle, nb, 0, 0, smap)) {
                snprintf(err, err_sz, "line %d: slot conflict in VLIW bundle", line_no);
                return -1;
            }
            uint8_t sw[4] = { 0, 0, 0, 0 };
            uint32_t swords[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < nb; i++) {
                sw[smap[i]] = bundle[i].width;
                swords[smap[i]] = bundle[i].word;
            }
            uint32_t tot = 0;
            uint16_t hdr = mvpu25_encode_pkt_hdr(sw, &tot);
            if (pc + tot > cap) {
                snprintf(err, err_sz, "output buffer overflow");
                return -1;
            }
            wr16(out + pc, hdr);
            size_t off = pc + 2;
            for (int i = 0; i < 4; i++) {
                if (sw[i] == 2) wr16(out + off, (uint16_t)swords[i]);
                else if (sw[i] == 4) wr32(out + off, swords[i]);
                off += sw[i];
            }
            pc += tot;
        }
    }

    // patch fixups
    for (int i = 0; i < n_fix; i++) {
        int32_t tgt = 0;
        int found = 0;
        for (int j = 0; j < n_syms; j++) {
            if (!strcmp(syms[j].name, fixups[i].target)) {
                tgt = (int32_t)syms[j].addr;
                found = 1;
                break;
            }
        }
        if (!found && parse_int(fixups[i].target, &tgt) == 0)
            found = 1;
        if (!found) {
            snprintf(err, err_sz, "undefined label: %s", fixups[i].target);
            return -1;
        }
        int32_t off = tgt - (int32_t)fixups[i].pc;
        uint32_t w = rd32(out + fixups[i].pc);
        if (fixups[i].kind == 1) {
            uint32_t u = (uint32_t)off;
            w |= (((u >> 11) & 1U) << 7) | (((u >> 1) & 0xfU) << 8) |
                (((u >> 5) & 0x3fU) << 25) | (((u >> 12) & 1U) << 31);
        } else {
            uint32_t u = (uint32_t)off;
            w |= (((u >> 12) & 0xffU) << 12) | (((u >> 11) & 1U) << 20) |
                (((u >> 1) & 0x3ffU) << 21) | (((u >> 20) & 1U) << 31);
        }
        wr32(out + fixups[i].pc, w);
    }

    *out_len = pc;
    return 0;
}
