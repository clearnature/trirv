/* 由 isa/gen_cvm_targets.py 从 isa/targets 自动生成，勿手改。 */
#ifndef TRV_CVM_TARGETS_H
#define TRV_CVM_TARGETS_H

typedef struct {
    const char *id;
    const char *name;
    int xlen_trit;
    int word_trytes;
    int nreg;              /* -1 表示规范尚未冻结 */
    int vm_available;      /* 1 = 当前有可执行 CVM 后端 */
    const char *status;
} CvmTargetSpec;

static const CvmTargetSpec CVM_TARGETS[] = {
    {"tri_rv20e", "TriRV20E", 20, 4, 16, 0, "planned"},
    {"tri_rv20_mcu", "TriRV20-MCU", 20, 4, 16, 0, "planned"},
    {"tri_rv40g", "TriRV40G", 40, 8, 32, 1, "partial"},
    {"tri_rv40a", "TriRV40A", 40, 8, 32, 0, "planned"},
    {"tri_rv80", "TriRV80", 80, 16, 32, 0, "planned"},
    {"tri_rv320v", "TriRV320V", 320, 64, 32, 0, "planned"},
    {"tri_rv640v", "TriRV640V", 640, 128, 32, 0, "planned"},
};

#define CVM_TARGET_COUNT (sizeof(CVM_TARGETS) / sizeof(CVM_TARGETS[0]))
#define CVM_DEFAULT_TARGET "tri_rv40g"
#define CVM_DEFAULT_XLEN 40
#define CVM_DEFAULT_WORD_TRYTES 8
#define CVM_DEFAULT_NREG 32
#define CVM_MISA_VALUE 0x40000000FC101125ULL
#define CVM_ACLINT_MTIME_BASE 0x10000000
#define CVM_ACLINT_MTIMECMP_BASE 0x10001000
#define CVM_ACLINT_REGISTER_WORD_TRYTES 8

/* CSR 地址（由 isa/isa.py 的 CSR 表生成） */
#define CVM_CSR_CYCLE 3072
#define CVM_CSR_INSTRET 3074
#define CVM_CSR_MCAUSE 834
#define CVM_CSR_MCYCLE 2816
#define CVM_CSR_MEPC 833
#define CVM_CSR_MIE 772
#define CVM_CSR_MINSTRET 2818
#define CVM_CSR_MIP 836
#define CVM_CSR_MISA 769
#define CVM_CSR_MSCRATCH 832
#define CVM_CSR_MSTATUS 768
#define CVM_CSR_MTIME 4096
#define CVM_CSR_MTIMECMP 4097
#define CVM_CSR_MTVAL 835
#define CVM_CSR_MTVEC 773
#define CVM_CSR_TIME 3073

#endif /* TRV_CVM_TARGETS_H */
