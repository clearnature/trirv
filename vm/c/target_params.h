/* 由 isa/gen_target_params.py 从 isa/targets 自动生成，勿手改。 */
#ifndef TRV_TARGET_PARAMS_H
#define TRV_TARGET_PARAMS_H

typedef struct {
    const char *id;
    const char *name;
    int xlen_trit;
    int word_trytes;
    int nreg;
    int nreg_field_trits;
    int instr_width_trits;
    int long_instr_width;
    int imm7_trits;
    int imm13_trits;
    int freg_count;
    int char_trytes;
    int int_trytes;
    int ptr_trytes;
    int long_long_trytes;
    int align_trytes;
    int vla_align_trytes;
    int stack_align_trytes;
    const char *stack_growth;
    const char *syscall_abi;
    const char *binary_c_mode;
    const char *backend;
    int default_target;
} TrvTargetParams;

static const TrvTargetParams TRV_TARGET_PARAMS[] = {
    {"tri_rv20e", "TriRV20E", 20, 4, 16, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL, NULL, NULL, NULL, 0},
    {"tri_rv20_mcu", "TriRV20-MCU", 20, 4, 16, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL, NULL, NULL, NULL, 0},
    {"tri_rv40g", "TriRV40G", 40, 8, 32, 4, 20, 40, 7, 13, 32, 1, 8, 8, 8, 8, 8, -1, "up", "ecall", "native", "legacy_tri_rv40", 1},
    {"tri_rv40a", "TriRV40A", 40, 8, 32, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL, NULL, NULL, NULL, 0},
    {"tri_rv80", "TriRV80", 80, 16, 32, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL, NULL, NULL, NULL, 0},
    {"tri_rv320v", "TriRV320V", 320, 64, 32, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL, NULL, NULL, NULL, 0},
    {"tri_rv640v", "TriRV640V", 640, 128, 32, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, NULL, NULL, NULL, NULL, 0},
};

#define TRV_TARGET_PARAMS_COUNT (sizeof(TRV_TARGET_PARAMS) / sizeof(TRV_TARGET_PARAMS[0]))

#endif /* TRV_TARGET_PARAMS_H */
