"""TriRV ISA —— 修正版编解码器。

关键修正：三进制字段按 3^lo 加权，不能用二进制 << 移位。
 trit 索引: t19(最高) ... t0(最低)，非平衡三进制 0/1/2。
"""
W = 20                      # 指令字长
MOD_W = 3 ** 20            # 指令模
NREG = 32                  # 物理寄存器数（D3 已撤销：4-trit 字段 0..31，对齐 RISC-V x0-x31）
XLEN = 40                  # 寄存器字长（ADR-01 v2：40 trit = 8 tryte = 64-bit base-243；2026-12-29）
MOD_X = 3 ** XLEN          # = 12157665459056928801 = 0xa8b8b452291fe821
HALF_X = (MOD_X - 1) // 2  # 3 补码正数上限 = 6078832729528464400

# ---------------------------------------------------------------------------
# ISA 设计决策（ternary-isa-design.md §9 D1–D5）——2026-11-18 正式拍板并固化。
# 结论：D1/D2/D4/D5 维持现状；D3 于 2026-11-19 撤销——回到 32 寄存器 / 4-trit 字段，
# 以对齐 RISC-V x0-x31，为 LLVM 后端与 RISC-V 生态复用让路。
# 机读字段（word_trits/xlen/regs/i_imm_trits/u_imm_trits）受决策一致性测试守卫；
# 改动任一参数前必须先读 §9 理由，并同步更新本字典与文档。
# ---------------------------------------------------------------------------
ISA_DECISIONS = {
    "D1": {
        "topic": "指令字长",
        "word_trits": 20,
        "rejected": "21 trit",
        "reason": "3^21≈2^33.28 并非精确 32-bit；20 trit 恰好填满 4 tryte 容器。"
                  "改 21 需 5 tryte 容器、PC 从 4*i 变 5*i，编码/跳转/对齐/全部 golden 失效。",
    },
    "D2": {
        "topic": "符号扩展",
        "scheme": "3's-complement + explicit s(u(v))",
        "rejected": "ALU 内部平衡三进制 (-1,0,1)",
        "reason": "模 3^40 为奇数、3 补码范围对称，无 INT_MIN/-1 溢出（ADR-01 v2：40=8 tryte=64-bit）；"
                  "s(u(v))/sign_extend_imm() 已被 ALU/访存/原子/CSR 四类差分 fuzz 验证，"
                  "改平衡三进制需重写两套 VM 算术核心且无正确性收益。",
    },
    "D3": {
        "topic": "寄存器字段",
        "regs": 32,
        "field_trits": 4,
        "applied": "2026-11-19: 27->32 寄存器, 字段 3->4 trit（撤销 11-18 的 27 寄存器方案）",
        "rejected": "27 寄存器 / 3-trit 字段：3^3=27 虽零浪费，但破坏 RISC-V x0-x31 ABI 与 LLVM 后端复用",
        "reason": "战略为'以开源 RISC-V 为规范标准、只换进制、不另建生态'，寄存器数必须与 x0-x31 对齐。"
                  "20 trit 恰好容纳 3+4+2+4+4+3：原空闲的 t6/t12/t16 并入 rd/rs1/rs2，指令字不扩长；"
                  "立即数布局完全不动（I 型仍 t13..t19，S/B 型 t3..t6+t17..t19，U/J 型 t7..t19），"
                  "故汇编器标签差值、编译器跳转逻辑零改动；别名表回到 RISC-V 标准编号。",
    },
    "D4": {
        "topic": "立即数位宽",
        "i_imm_trits": 7,
        "u_imm_trits": 13,
        "rejected": "加宽立即数字段",
        "reason": "大常数已由 LUI+ADDI（编译器 load_imm 分段）覆盖全 40-trit 幅值，"
                  "并经全幅差分 fuzz 验证；加宽字段会重排全部编码格式。",
    },
    "D5": {
        "topic": "数据字长",
        "xlen": 40,
        "applied": "2026-12-29（ADR-01 v2）：45→40 trit（9→8 tryte），推翻 11-18 的 45-trit 拍板"
                   "（历史：11-18 曾试改 40 trit 后撤回）",
        "rejected": "45 trit（9 tryte）：3^45 超 uint64，宿主打包/互操作需双字搬运；"
                    "40 trit 时 MOD_X=3^40 恰好无损装 uint64",
        "reason": "long=pointer=40 trit 同宽 = 8 tryte = 64-bit base-243（ADR-01 v2）；"
                  "8-tryte 数据字与 4-tryte 全宽指令 2:1 对齐，流制密度友好。",
    },
}

# 字段 (lo, hi)
# D3 撤销（2026-11-19）：rd/rs1/rs2 回到 4 trit（32 寄存器），吃掉原先空闲的
# t6/t12/t16 三位，20 trit 恰好用满：3(opcode)+4(rd)+2(funct)+4(rs1)+4(rs2)+3(funct2)=20。
# 立即数布局完全不变：I 型 imm=t13..t19=rs2(4)+funct2(3)=7 trit；
# S/B 型 imm=t3..t6(复用无 rd 的位置)+t17..t19；U/J 型 imm=t7..t19。
F = {
    "opcode": (0, 2),
    "rd":     (3, 6),   # 4-trit (0..31)，原 t6 空闲位已并入
    "funct":  (7, 8),
    "rs1":    (9, 12),  # 4-trit，原 t12 空闲位已并入
    "rs2":    (13, 16), # 4-trit，原 t16 空闲位已并入
    "funct2": (17, 19),
}

# 长指令（ADR-63）：40 trit = 8 tryte；opcode 26 为长指令标记，
# t3..t5 为 class（0=FMA），t6..t39 为 class 相关 payload。
LONG_W = 40
MOD_L = 3 ** LONG_W
LONG_OPCODE = 26
LONG_CLASS_FMA = 0
LONG_F = {
    "op": (0, 2),
    "class": (3, 5),
    "rd": (6, 9),
    "rs1": (10, 13),
    "rs2": (14, 17),
    "rs3": (18, 21),
    "var": (22, 23),
    "rm": (24, 25),
    "prec": (26, 26),
    "reserved": (27, 39),
}
FMA_VAR = {"FMADD": 0, "FMSUB": 1, "FNMSUB": 2, "FNMADD": 3}
FMA_RM = {"RNE": 0, "RTZ": 1, "RDN": 2, "RUP": 3, "RMM": 4}

OPCODE = {
    "OP":0, "OP-IMM":1, "LOAD":2, "STORE":3, "BRANCH":4,
    "JAL":5, "JALR":6, "LUI":7, "AUIPC":8, "SYSTEM":9,
    "FENCE":10, "T-LOGIC":11, "T-PACK":12,
    "ZICSR":16, "PRIV":17,          # Zicsr  CSR 读写 / 特权指令（三进制扩展）
    "M-EXT":13, "DIV-EXT":14, "REM-EXT":15,  # M 扩展（复用空闲 opcode，见 INST）
    "ATOMIC":18,                    # A 扩展：LR/SC + AMO（原子读改写）
    "F-ARITH":19, "F-MEM":20, "F-CMP":21,    # F 扩展：浮点算术/边界转换/比较（P2，见 §5.1）
    "T-LIT":22,                     # 文字运算（LIT0/1/2 已实现，§6.1）
    "TC":23,                        # TC 压缩标识（首 tryte mod 27 == 23 → 15-trit 短格式）
    "LONG":26,                      # 长指令标记（ADR-63；40 trit = 8 tryte）
}
# 常用 M 态 CSR 地址（沿用 RISC-V 编号，均 < 3^7=2187 可放入 imm7 字段）
CSR = {
    "mstatus":0x300, "mie":0x304, "mtvec":0x305, "mscratch":0x340,
    "misa":0x301,
    # D-05：mtime/mtimecmp 迁出标准冲突地址，暂放私有过渡区 0x1000/0x1001
    # （ACLINT MMIO 平台映射见 isa/platform.py）；0xB00=mcycle、0xB02=minstret、0xC01=time 归位/补齐。
    "mcycle":0xB00, "minstret":0xB02, "time":0xC01,
    "cycle":0xC00, "instret":0xC02,
    "mtime":0x1000, "mtimecmp":0x1001,
    "mepc":0x341, "mcause":0x342, "mtval":0x343, "mip":0x344,
}

# ADR-64：CSR 地址编码的 4320D 拓扑约束（2027-01-02）。
# 数学依据（/data/work/discrete-mathematics，只读形式化证明）：
#   Sovereign.Algebra.Holographic.4320D:
#     dim-4320-expanded : 4320 ≡ 2 * 12 * 36 * 5
#     t6-yao-space = 729 * 6 = 4374；gauge-redundancy-54 = 54（27×2）
#     dim-4320-729 : 4320 ≡ t6-yao-space ∸ gauge-redundancy-54
#   Sovereign.Application.Geometry.ProjectiveOrbit:
#     total-yao-space = 729*6 = 4374；info-dim-4320 = 729*6 ∸ 54
#     shao-yong-identity : 729*6 ∸ 54 ≡ 4320
#   Sovereign.Synthesis.Combinatorics.BurnsideT6:
#     yao-4320；S4 注明 4320 是独立信息维度（非 Burnside 轨道条数）；
#     S5/S6 证明 G=(C₃)³×C₂（|G|=54）在 T⁶ 上的实际轨道划分为 14 条
#     （1 条 27 点 + 13 条 54 点 = 729 点）。
#   Sovereign.Algebra.Analytic.SpecialValues:
#     fact-6 : 720 ≡ 720；fact-recurrence-6 : 720 ≡ 6 * 120
#   docs/discrete-projective-geometry.md：
#     54 记为“ECC 拓扑冗余”（规范群 |(C₃)³⋊C₂|），4320 为独立信息维度。
#
# 编码落实（不改 ADR-06 的 wire 编码：低区 imm7 / 高区 imm7+2187）：
#   原始地址域 2×3^7 = 4374 = 6×729 = 6 个结构轴 × T⁶ 格点（729=3^6）。
#   每轴取 6! = 720 个唯一因果序列（全排列）作为有效信息轨道，
#   轴内偏移 720..728 共 9 个、6×9=54 个为 ECC 拓扑冗余（非法编码）。
#   有效地址总数 = 6×720 = 4320；主循环（Master Cycle）= 720×6 = 4320。
#   6 个轴各 729：轴 0..2 在低区（0..2186），轴 3..5 在高区（2187..4373）。
#   标准 RISC-V CSR 编号 0..4095 不在 54 个冗余空洞内，保持原编号不变。
#
# 层级边界（ADR-64，必须与 2b/t 物理层分开）：
#   - 本函数只在 ISA 语义层/原生三进制地址域工作：语义地址域 = 7 trit × 2 bank
#     = 2×3^7 = 4374 槽，其中 4320 有效、54 个 ECC 拓扑空洞；线上仍按低区
#     imm7 与高区 imm7+2187 两段编码。
#   - 2b/t 物理层（每 trit 2 bit）是另一层：8 trit×2 bit = 16 bit 容器
#     （65536 个位串；逐 trit 合法三进制 3^8=6561；含 11 非法 58975），或
#     15b 直驱变体（1 bank bit + 7×2b/t）接 54×80 硬件矩阵；均属硬核/RTL
#     规划，当前未实现。当前 VM 软核走 base-243/原生三进制，不建模 2b/t、
#     不实现 11 陷阱。4320 不是 16-bit 2b/t 常量。
CSR_AXIS_SPAN = 729            # 3^6：每轴 T⁶ 格点数（原始地址步距）
CSR_AXIS_COUNT = 6             # 6 个结构轴（six axes）
CSR_VALID_PER_AXIS = 720       # 6!：每轴唯一因果序列（全排列）数
CSR_ECC_PER_AXIS = 9           # 729 - 720：每轴 ECC 拓扑冗余
CSR_ECC_REDUNDANCY = 54        # 6 × 9 = 2 × 27 = |(C₃)³ ⋊ C₂|
CSR_RAW_SPACE = 4374           # 6 × 729 = 2 × 3^7（ADR-06 原始编码域）
CSR_SPACE = 4320               # 6 × 720 = 4374 - 54（有效地址域）


def csr_topology(addr):
    """ADR-64：解码 CSR 地址的 4320D 拓扑坐标。

    返回 (axis, rank)：axis∈0..5 为结构轴，rank∈0..719 为 6! 全排列序号；
    addr 不在 6×729 原始域、或落在轴内 ECC 冗余区（rank 720..728）时返回 None。
    """
    if not isinstance(addr, int) or addr < 0 or addr >= CSR_RAW_SPACE:
        return None
    axis, rank = divmod(addr, CSR_AXIS_SPAN)
    if rank >= CSR_VALID_PER_AXIS:
        return None
    return axis, rank


def csr_topology_ok(addr):
    """ADR-64：CSR 地址是否是 4320 个有效信息轨道编码之一。"""
    return csr_topology(addr) is not None


# mstatus 位布局（二进制控制位，存于 40-trit 字中）
MSTATUS_MIE  = 1 << 3      # 机器中断使能
MSTATUS_MPIE = 1 << 4      # 中断前的 MIE
MSTATUS_MPP_SHIFT = 11     # 中断前特权级 (bits 11-12)
CAUSE_ILLEGAL = 2          # 非法指令
CAUSE_ECALL_U = 11         # 来自 U 态的环境调用
CAUSE_MTIMER  = (1 << 63) | 7   # 机器定时器中断（RISC-V 风格最高位置 1）
CAUSE_MSI    = (1 << 63) | 3   # 机器软件中断（ADR-23①：mipi 5014 核间中断）
OPCODE_NAME = {v: k for k, v in OPCODE.items()}

# 指令 -> (opcode, funct, funct2, 格式)
INST = {
    # R-type: OP
    "ADD":(0,0,0,"R"), "SUB":(0,0,1,"R"), "SLL":(0,1,0,"R"),
    "SLT":(0,1,1,"R"), "SLTU":(0,1,2,"R"), "XOR":(0,2,0,"R"),
    "SRL":(0,2,1,"R"), "SRA":(0,2,2,"R"), "OR":(0,3,0,"R"), "AND":(0,3,1,"R"),
    # M 扩展：高低位乘法 + 无符号除法（复用 opcode 13/14/15 的 funct 变体）
    # funct 为 2-trit(0..8)，funct2 为 3-trit(0..26)，组合唯一即可
    "MUL":(13,0,0,"R"), "MULH":(13,1,0,"R"), "MULHSU":(13,2,0,"R"), "MULHU":(13,3,0,"R"),
    "DIV":(14,0,0,"R"), "DIVU":(14,1,0,"R"),
    "REM":(15,0,0,"R"), "REMU":(15,1,0,"R"),
    # I-type: OP-IMM
    "ADDI":(1,0,0,"I"), "SLTI":(1,1,0,"I"), "SLTIU":(1,5,0,"I"),
    "XORI":(1,2,0,"I"), "ORI":(1,3,0,"I"), "ANDI":(1,6,0,"I"),
    "SLLI":(1,4,0,"I"), "SRLI":(1,7,0,"I"), "SRAI":(1,8,0,"I"),
    # I-type: LOAD
    "LB":(2,0,0,"I"), "LH":(2,1,0,"I"), "LW":(2,2,0,"I"),
    "LBU":(2,3,0,"I"), "LHU":(2,4,0,"I"),
    "LW4":(2,5,0,"I"),   # 4-tryte = 20-trit 装载（__tint2 档）：半阈值 (3^20-1)/2 符号扩展到 40-trit
    # S-type: STORE
    "SB":(3,0,0,"S"), "SH":(3,1,0,"S"), "SW":(3,2,0,"S"),
    "SW4":(3,3,0,"S"),   # 4-tryte 存储（__tint2 档）：低 20-trit 截断（mod 3^20）
    # B-type: BRANCH
    "BEQ":(4,0,0,"B"), "BNE":(4,1,0,"B"), "BLT":(4,2,0,"B"),
    "BGE":(4,3,0,"B"), "BLTU":(4,4,0,"B"), "BGEU":(4,5,0,"B"),
    # J/U/I/SYSTEM
    "JAL":(5,0,0,"J"), "JALR":(6,0,0,"I"), "LUI":(7,0,0,"U"),
    # SYSTEM: ECALL/EBREAK 用 funct 区分（funct2 区 t17..t19 与 I-type imm 高位重叠，
    # 不能用来区分 I-type 指令，否则 EBREAK 永远解成 ECALL）。funct 字段 t7..t8 空闲可用。
    "AUIPC":(8,0,0,"U"), "ECALL":(9,0,0,"I"), "EBREAK":(9,1,0,"I"),
    "FENCE":(10,0,0,"I"), "FENCE.I":(10,1,0,"I"),   # ADR-05：Zifencei 占位（统一内存 VM 为空操作）
    # T-LOGIC (R-type)
    "TMIN":(11,0,0,"R"), "TMAX":(11,0,1,"R"), "TNOT":(11,0,2,"R"),
    "TAND":(11,1,0,"R"), "TOR":(11,1,1,"R"), "TNEG":(11,1,2,"R"),
    # TSEXT: 单操作数（rs1），funct=2；把 rs1 低 5 trit(1 tryte) 按 3 补码符号扩展到 40 trit
    "TSEXT":(11,2,0,"R"),
    "TPACK":(12,0,0,"R"), "TUNPACK":(12,0,1,"R"),
    # T-LIT（opcode 22，§6.1）：Post 文字运算 literal x^a，逐 trit 循环
    "LIT0":(22,0,0,"R"), "LIT1":(22,1,0,"R"), "LIT2":(22,2,0,"R"),
    # ZICSR: I-type，csr 号编码在 imm[6:0] 字段，rs1 字段为源寄存器（读/写值）或立即数
    "CSRRW":(16,0,0,"I"), "CSRRS":(16,1,0,"I"), "CSRRC":(16,2,0,"I"),
    "CSRRWI":(16,3,0,"I"), "CSRRSI":(16,4,0,"I"), "CSRRCI":(16,5,0,"I"),
    # PRIV: I-type，无有效操作数（编码占位），trap 返回与等待中断
    "MRET":(17,0,0,"I"), "WFI":(17,1,0,"I"),    # CSR 高区（ADR-06）：地址 2187–4373 = imm7+2187，funct 2–7 同六条 Zicsr 语义
    "CSRRW.H":(9,2,0,"I"), "CSRRS.H":(9,3,0,"I"), "CSRRC.H":(9,4,0,"I"),
    "CSRRWI.H":(9,5,0,"I"), "CSRRSI.H":(9,6,0,"I"), "CSRRCI.H":(9,7,0,"I"),
    # A 扩展 (R-type)：rs1=地址，rs2=源值，rd=旧值（LR 的 rs2 忽略，SC 的 rd=成功标志）
    # funct=0: 保留集指令；funct=1: AMO 读改写
    "LRW":(18,0,0,"R"), "SCW":(18,0,1,"R"),
    "AMOADD":(18,1,0,"R"), "AMOSWAP":(18,1,1,"R"), "AMOAND":(18,1,2,"R"),
    "AMOOR":(18,1,3,"R"), "AMOXOR":(18,1,4,"R"), "AMOMIN":(18,1,5,"R"), "AMOMAX":(18,1,6,"R"),
    "AMOMINU":(18,1,7,"R"), "AMOMAXU":(18,1,8,"R"),
    # F 扩展（P2）：rd/rs1/rs2 字段对 F-ARITH/F-CMP 是 freg 编号；
    # F-MEM 的 rs1 是整数地址寄存器、rd 是 freg（FLW）或 rs2 是 freg（FSW）。
    # funct2 低 1 trit 表示档位：0=TF20(.S) 1=TF40(.D)，本阶段先实现 TF40。
    "FADD":(19,0,1,"R"), "FSUB":(19,1,1,"R"), "FMUL":(19,2,1,"R"),
    "FDIV":(19,3,1,"R"), "FSQRT":(19,4,1,"R"),
    "FADD.S":(19,0,0,"R"), "FSUB.S":(19,1,0,"R"), "FMUL.S":(19,2,0,"R"),
    "FDIV.S":(19,3,0,"R"), "FSQRT.S":(19,4,0,"R"),
    # F-MEM：档位不能放 funct2（I/S 型的 t17..t19 是立即数一部分），改编码进 funct：
    #   funct 0/1=FLW.S/.D，2/3=FSW.S/.D，4/5=FCVT.W.S/.D（整数←freg），6/7=FCVT.F.S/.D
    "FLW":(20,1,0,"I"), "FSW":(20,3,0,"S"),
    "FLW.S":(20,0,0,"I"), "FSW.S":(20,2,0,"S"),
    "FCVT.W":(20,5,0,"R"), "FCVT.F":(20,7,0,"R"),
    # FCVT.W.T：向零截断（rtz）变体——C 的 (int) cast 与 wasm trunc_f64 语义
    # （对齐 RISC-V FCVT 强制 rtz 的先例；funct 2-trit 恰余 8 槽）。拍板 2026-11-21。
    "FCVT.W.T":(20,8,0,"R"),
    "FEQ":(21,0,1,"R"), "FLT":(21,1,1,"R"), "FLE":(21,2,1,"R"),
    # P3：TF20 档比较（funct2=0，与上面的 TF40 funct2=1 不撞码）
    "FEQ.S":(21,0,0,"R"), "FLT.S":(21,1,0,"R"), "FLE.S":(21,2,0,"R"),
    # 长指令前缀（ADR-63）：opcode 26 / class 0 FMA，fmt="L"；元组沿用
    # (op, funct, funct2, fmt) 形状，funct=var（0..3），funct2=prec（0=TF20,1=TF40）。
    # 实际 40-trit 字段见 LONG_F / encode_long_word / decode_long。
    "FMADD.TF20":(26,0,0,"L"), "FMADD.TF40":(26,0,1,"L"),
    "FMSUB.TF20":(26,1,0,"L"), "FMSUB.TF40":(26,1,1,"L"),
    "FNMSUB.TF20":(26,2,0,"L"), "FNMSUB.TF40":(26,2,1,"L"),
    "FNMADD.TF20":(26,3,0,"L"), "FNMADD.TF40":(26,3,1,"L"),
}

def get_field(v, lo, hi):
    return (v // (3 ** lo)) % (3 ** (hi - lo + 1))

def put_field(v, lo, hi, x):
    """把字段 x 放入 [lo,hi]；该区间须为 0。按 3^lo 加法叠加。"""
    w = hi - lo + 1
    if not 0 <= x < 3 ** w:
        raise ValueError(f"字段 x={x} 超出 {w} trit (max {3**w-1})")   # B4：显式 raise，-O 下 assert 会失效
    if get_field(v, lo, hi) != 0:
        raise ValueError(f"目标字段 [{hi}:{lo}] 区间非零")
    return v + x * (3 ** lo)

def trit_str(v, width=W):
    ds = []
    for _ in range(width):
        ds.append(str(v % 3)); v //= 3
    if v != 0:
        raise ValueError(f"值溢出 width trit")   # B4：显式 raise（-O 下 assert 失效）
    return "".join(reversed(ds))

def to_signed_word(v):
    v %= MOD_X
    return v if v <= HALF_X else v - MOD_X

def from_signed_word(sv):
    return sv % MOD_X

def sign_extend_imm(imm, ntrits=7):
    """n-trit 立即数符号扩展到 40-trit 字（3 补码）。"""
    mod = 3 ** ntrits
    half = (mod - 1) // 2
    sv = imm if imm <= half else imm - mod
    return from_signed_word(sv)

# ---------- 编码 ----------
def enc_R(op, funct2, rs2, rs1, funct, rd):
    v = 0
    for key, val in [("opcode",op),("rd",rd),("funct",funct),
                     ("rs1",rs1),("rs2",rs2),("funct2",funct2)]:
        lo, hi = F[key]; v = put_field(v, lo, hi, val)
    return v


def _imm_bits(imm, width):
    """立即数 → width-trit 3-补码位模式（B3 修复，L1a ISA 加固）。
    语义与 parse_int 对齐：负数 -lim..-1 回绕为位模式；正数 0..mod-1 直写；
    越出 [-lim, mod-1] 即 raise——杜绝 `imm % (3**w)` 静默截断（B3）。"""
    mod = 3 ** width
    lim = (mod - 1) // 2
    if not -lim <= imm <= mod - 1:
        raise ValueError(f"立即数 {imm} 超出 {width}-trit 范围 [-{lim}, {mod-1}]")
    return imm % mod

def enc_I(op, imm7, rs1, funct, rd):
    v = 0
    for key, val in [("opcode",op),("rd",rd),("funct",funct),("rs1",rs1)]:
        lo, hi = F[key]; v = put_field(v, lo, hi, val)
    # I-type imm[6:0] 占 t13..t19 (7 trit)
    v = put_field(v, 13, 19, _imm_bits(imm7, 7))
    return v

def enc_S(op, imm7, rs2, rs1, funct):
    v = 0
    for key, val in [("opcode",op),("funct",funct),("rs1",rs1),("rs2",rs2)]:
        lo, hi = F[key]; v = put_field(v, lo, hi, val)
    lo_i = imm7 % (3**4)          # imm[3:0] -> t3..t6 (rd 位置)
    hi_i = imm7 // (3**4)         # imm[6:4] -> t17..t19
    v = put_field(v, 3, 6, lo_i)
    v = put_field(v, 17, 19, hi_i)
    return v

def enc_U(op, imm13, rd):
    v = 0
    for key, val in [("opcode",op),("rd",rd)]:
        lo, hi = F[key]; v = put_field(v, lo, hi, val)
    v = put_field(v, 7, 19, _imm_bits(imm13, 13))
    return v

def encode_long_word(name, rd=0, rs1=0, rs2=0, rs3=0, rm=0):
    """ADR-63 长指令编码（当前仅 class 0 FMA）。

    name 必须是 INST 中 fmt='L' 的助记符；返回 40-trit 整数（0..3^40-1）。
    rm ∈ 0..4（RNE/RTZ/RDN/RUP/RMM）；var/prec 取自 name 对应的 INST 元组。
    """
    ent = INST.get(name)
    if ent is None or ent[3] != "L":
        raise ValueError(f"encode_long_word: 非长指令助记符 {name!r}")
    _, var, prec, _ = ent
    if not isinstance(rm, int) or not 0 <= rm <= 4:
        raise ValueError(f"encode_long_word: rm 须在 0..4，got {rm!r}")
    for k, val in (("rd", rd), ("rs1", rs1), ("rs2", rs2), ("rs3", rs3)):
        if not isinstance(val, int) or not 0 <= val < NREG:
            raise ValueError(f"encode_long_word: {k} 须在 0..31，got {val!r}")
    v = 0
    v = put_field(v, 0, 2, LONG_OPCODE)
    v = put_field(v, 3, 5, LONG_CLASS_FMA)
    v = put_field(v, 6, 9, rd)
    v = put_field(v, 10, 13, rs1)
    v = put_field(v, 14, 17, rs2)
    v = put_field(v, 18, 21, rs3)
    v = put_field(v, 22, 23, var)
    v = put_field(v, 24, 25, rm)
    v = put_field(v, 26, 26, prec)
    # reserved t27..t39 保持 0
    return v


def encode(name, rd=0, rs1=0, rs2=0, imm=0, rs3=0, rm=0):
    op, funct, funct2, fmt = INST[name]
    if fmt == "L":
        return encode_long_word(name, rd=rd, rs1=rs1, rs2=rs2, rs3=rs3, rm=rm)
    if fmt == "R":
        return enc_R(op, funct2, rs2, rs1, funct, rd)
    if fmt == "I":
        return enc_I(op, _imm_bits(imm, 7), rs1, funct, rd)
    if fmt in ("S", "B"):
        return enc_S(op, _imm_bits(imm, 7), rs2, rs1, funct)
    if fmt in ("U", "J"):
        return enc_U(op, _imm_bits(imm, 13), rd)
    raise ValueError(fmt)

def decode_long(inst):
    """解码 40-trit 长指令（ADR-63）。非法保留字段/寄存器返回 inst=None。"""
    if not 0 <= inst < MOD_L:
        raise ValueError(f"decode_long: 长指令超出 40-trit 值域: {inst}")
    raw = inst
    opc = get_field(raw, 0, 2)
    cls = get_field(raw, 3, 5)
    d = {
        "raw": raw, "trits": trit_str(raw, LONG_W), "opcode": opc,
        "opname": OPCODE_NAME.get(opc, "?"), "inst": None,
        "rd": get_field(raw, 6, 9), "rs1": get_field(raw, 10, 13),
        "rs2": get_field(raw, 14, 17), "rs3": get_field(raw, 18, 21),
        "class": cls, "var": get_field(raw, 22, 23),
        "rm": get_field(raw, 24, 25), "prec": get_field(raw, 26, 26),
        # 兼容短指令 decode 的字典形状：funct=var、funct2=prec（元组选择子）
        "funct": get_field(raw, 22, 23), "funct2": get_field(raw, 26, 26),
        "long": True,
    }
    if opc != LONG_OPCODE or cls != LONG_CLASS_FMA:
        return d
    if any(d[k] >= NREG for k in ("rd", "rs1", "rs2", "rs3")):
        return d
    if d["var"] > 3 or d["rm"] > 4 or d["prec"] > 1:
        return d
    if get_field(raw, 27, 39) != 0:
        return d
    for nm, (o, var, prec, fmt) in INST.items():
        if fmt == "L" and var == d["var"] and prec == d["prec"]:
            d["inst"] = nm
            break
    return d


def decode(inst):
    # ADR-63：opcode 26 永远是长指令前缀（40 trit 完整字；槽制低半字必须先
    # 由取指器与高半字合并，不能单独送 decode）。因此按低 3 trit 判定长指令，
    # 不能只看数值是否 ≥ 3^20——全零寄存器/rm 的合法长指令数值可能 < 3^20。
    if inst >= 0 and (inst % 27) == LONG_OPCODE:
        return decode_long(inst)
    if inst >= MOD_W:
        return decode_long(inst)
    op = get_field(inst, 0, 2)
    name = None
    for k, (o, f, f2, fmt) in INST.items():
        if o != op: continue
        if fmt == "L": continue
        # U/J 格式没有 funct 字段（t7..t19 全是立即数），直接匹配
        if fmt in ("U", "J"):
            name = k; break
        fc = get_field(inst, 7, 8)
        if f != fc: continue
        if fmt == "R" and f2 != get_field(inst, 17, 19):
            continue
        name = k; break
    def _f(key):
        lo, hi = F[key]
        return get_field(inst, lo, hi)
    d = {
        "raw": inst, "trits": trit_str(inst), "opcode": op,
        "opname": OPCODE_NAME.get(op, "?"), "inst": name,
        "rd": _f("rd"), "funct": _f("funct"), "rs1": _f("rs1"),
        "rs2": _f("rs2"), "funct2": _f("funct2"),
        "long": False,
    }
    if name and INST[name][3] in ("U", "J"):
        d["imm"] = get_field(inst, 7, 19)          # U/J: imm 在 t7..t19
    elif name and INST[name][3] == "I":
        d["imm"] = get_field(inst, 13, 19)         # I: imm 在 t13..t19
    elif name and INST[name][3] in ("S", "B"):
        lo = get_field(inst, 3, 6)                  # S/B: imm 分散在 t3..t6 与 t17..t19
        hi = get_field(inst, 17, 19)
        d["imm"] = hi * (3**4) + lo
    return d

# ---------------------------------------------------------------------------
# TC 压缩指令（T10b，2026-11-23）：15-trit / 3-tryte 对齐短格式
# 判别式：首 tryte % 27 == 23 → C 格式；否则 20-trit 全宽
# 编码：t0-t2=opcode 23（固定），t3-t4=子格式，t5-t14=payload（10 trit）
# ---------------------------------------------------------------------------

TC_OPCODE = 23
# TC v2 子格式（2026-11-23 T10e 数据拍板，覆盖 musl 语料 30.4% 槽）：
#   sf0 C-ADDI rd_s, rs1_s, imm4 —— 双寄存器窗内 ADDI（rd==rs1 即自增形态），±40
#   sf1 C-LWs  r_s, off7 —— 帧相对装载（基址隐含 s0），±1093
#   sf2 C-SWs  r_s, off7 —— 帧相对存储（基址隐含 s0）
#   sf3 C-BEQ  r_s, delta7 —— vs zero 分支，步距槽位 ×4 tryte，±1093
#   sf4 C-BNE  r_s, delta7
C_SUBFORMATS = {"C-ADDI": 0, "C-LWs": 1, "C-SWs": 2, "C-BEQ": 3, "C-BNE": 4,
                "C-J": 5}          # sf5：t5=link(0=J/1=JAL), t6-t14=imm9 跳转量（ADR-03）
# TC 寄存器窗口（canonical 映射，双 VM 与编译器一致遵照本表）。
# T10e 实测：本代码生成的热点寄存器是 t 系临时（5,6,7）+ s0 帧指针（8）+
# s1 持久局部（9）+ a 系（10-12）；原 ABI 窗口 {a0-a3,s0,s1,x14,x15} 对 musl
# 语料命中率仅 0.8%，重映射后分支/ADDI 类命中 9.3%。
C_REGS = (5, 6, 7, 8, 9, 10, 11, 12)   # t0 t1 t2 s0 s1 a0 a1 a2

def is_c_format(first_tryte):
    """首 tryte 判宽：%27 == 23 → C 格式（3 tryte）；否则全宽（4 tryte）。"""
    return (first_tryte % 27) == TC_OPCODE

def encode_c(subformat, reg_s, imm7):
    """编码 15-trit C 格式 → 3 tryte（每 tryte 5 trit，值 0..242）。
    trit 布局：t0-t2=opcode 23(固定), t3-t4=subformat, t5-t7=reg_s, t8-t14=imm7
    （imm7 的有效宽度随子格式：帧窗/分支用全 7 trit）
    """
    trits = [0] * 15
    trits[0] = 2; trits[1] = 1; trits[2] = 2       # opcode 23
    trits[3] = subformat % 3
    trits[4] = (subformat // 3) % 3
    trits[5] = reg_s % 3
    trits[6] = (reg_s // 3) % 3
    trits[7] = (reg_s // 9) % 3
    im = imm7 % 2187
    for i in range(7):
        trits[8 + i] = im % 3
        im //= 3
    # 打包为 3 tryte（每 tryte 5 trit，权重 3^0..3^4）
    return [sum(trits[i*5+j] * (3**j) for j in range(5) if i*5+j < 15)
            for i in range(3)]

def encode_c_jump(link, delta9):
    """sf5 C-J/C-JAL（ADR-03）：link=0→C-J(rd=zero)/1→C-JAL(rd=ra)；
    delta9 = 跳转量（9-trit 3 补码 ±9841，单位随执行模式：槽制=槽、流制=tryte）。"""
    if not (-9841 <= delta9 <= 9841):
        raise ValueError("encode_c_jump: delta9 超窗 %d（±9841）" % delta9)
    im = delta9 % 19683
    return encode_c(5, (link % 3) + (im % 9) * 3, im // 9)

def encode_c_word(subformat, reg_s, imm7):
    """encode_c 的词形态：3 tryte → 20-trit 槽词（高 5 trit 零填充）。
    槽制引擎执行 TC 词与流制 pack_stream 共用此口径。"""
    t = encode_c(subformat, reg_s, imm7)
    return sum(v * (243 ** i) for i, v in enumerate(t))

def encode_c_addi(rd_s, rs1_s, imm4):
    """C-ADDI v2（sf0）专用：双窗口寄存器 + 4-trit 立即数。
    t5-t7=rd_s, t8-t10=rs1_s, t11-t14=imm4（3 补码 ±40）。"""
    return encode_c(0, rd_s, (rs1_s % 27) + (imm4 % 81) * 27)

def decode_c(trytes):
    """解码 3 tryte（每 tryte 5 trit）→ C 格式字典。"""
    trits = []
    for t in trytes:
        for _ in range(5):
            trits.append(t % 3)
            t //= 3
    opcode = trits[0] + trits[1]*3 + trits[2]*9
    subformat = trits[3] + trits[4]*3
    reg_s = trits[5] + trits[6]*3 + trits[7]*9
    imm7 = sum(trits[8+i] * (3**i) for i in range(7))
    d = {"opcode": opcode, "subformat": subformat,
         "reg_s": reg_s, "imm7": imm7}
    # sf5（C-J/C-JAL，ADR-03）：t5=link，t6-t14=imm9。机械域（reg_s/imm7）
    # 不动，增量视图在此统一给出：imm9 = (reg_s//3) + imm7*9
    d["link"] = reg_s % 3
    d["imm9"] = (reg_s // 3) + imm7 * 9
    return d


# ---------------------------------------------------------------------------
# TRV2 打包格式（B1① 正式化，2026-11-23 拍板 74cbad1）：
#   文件 = magic "TRV2" + version + n_trytes + n_seg + tryte 流 + 段表
#   流内指令变长：首 tryte %27 >= 23 → TC 3 tryte；否则全宽 4 tryte
#   （全宽 opcode 仅用 0-22，23-26 恒空闲 → 判宽无歧义）
#   跳转立即数 = tryte delta（TRV1 槽制的 slot delta 迁移到流制）
# 双引擎兼容：TRV1 文件走槽制引擎（历史生态不动），TRV2 走流制引擎；
# 编译器按输出后缀 .trv2 / TRV_FORMAT=2 发射 TRV2（RISC-V「C 是可选
# 编码」同款策略——TRV1 二进制含烘焙槽制地址常量，无符号表不可自动迁移）。
# ---------------------------------------------------------------------------

def c_word_width(w):
    """指令词 → 流内宽度（TC=3、全宽=4、长指令=8 tryte）。"""
    if w >= MOD_W:
        return 8
    return 3 if (w % 243) % 27 == 23 else 4

def pack_stream(words, require_12tryte=False):
    """slot words → tryte 流（TC 取低 3 tryte，全宽取 4，长指令取 8）。

    require_12tryte=True 时启用 D-03 的 **可选 12-tryte 包契约**：流必须由
    整包组成，每包只能 3 条 TI（4+4+4）或 4 条 TC（3+3+3+3），不混用；
    未启用时保持原来的逐条 3/4 tryte 混合流（默认行为不变）。
    长指令（40-trit 单元素，或 20-trit 低半字 op=26 与其高半字成对）宽 8，
    不兼容 12-tryte 纯包契约，启用时显式拒绝。
    """
    tokens = []                      # (word, width)；长指令为单个 40-trit 元素
    for w in words:
        if w >= MOD_L:
            raise ValueError("pack_stream: 长指令超出 40-trit 值域")
        if (w % 27) == LONG_OPCODE:
            tokens.append((w, 8))
        else:
            tokens.append((w, c_word_width(w)))
    widths = [n for _, n in tokens]
    if require_12tryte and any(n == 8 for n in widths):
        raise ValueError("12-tryte 包契约不支持长指令（8 tryte）")
    if require_12tryte:
        i = 0
        while i < len(tokens):
            total = 0
            j = i
            while j < len(tokens) and total < 12:
                total += widths[j]
                j += 1
            if total != 12 or not (widths[i:j] == [4, 4, 4] or widths[i:j] == [3, 3, 3, 3]):
                raise ValueError(
                    "12-tryte 包契约违约：包必须以 3 TI(4+4+4) 或 4 TC(3+3+3+3) 构成，"
                    f"当前 slot {i} 起宽度={widths[i:j]}")
            i = j
    out = []
    for w, n in tokens:
        for i in range(n):
            out.append((w // (3 ** (5 * i))) % 243)
    return out

def stream_to_words(trytes):
    """tryte 流 → words（TC 高段零填充；长指令为 40-trit 单元素）。
    截断流（尾部不足一个完整字）→ ValueError 响亮报错（不静默读错位）。"""
    words = []
    i = 0
    while i < len(trytes):
        first = trytes[i] % 27
        n = 8 if first == 26 else (3 if first == 23 else 4)
        if i + n > len(trytes):
            raise ValueError(
                f"tryte 流截断：偏移 {i} 处需要 {n} tryte，只剩 {len(trytes)-i}")
        v = 0
        for j in range(n):
            v += trytes[i + j] * (3 ** (5 * j))
        words.append(v)
        i += n
    return words

def migrate_trv1_stream(words):
    """槽制指令序列 → TRV2 tryte 流：跳转 imm 从 slot delta 重写为 tryte delta。

    输入为指令 token 列表（长指令为单个 40-trit 元素，槽数按 2 计；短指令
    20-trit，槽数 1）。覆盖：全宽 BR 六向、JAL、TC 分支 C-BEQ/C-BNE/C-J；
    含长指令时按 token 的 slot_start 建立 slot→流偏移映射。
    约束（B1① 兼容策略）：程序不得含烘焙地址常量（函数地址 LUI/ADDI
    序列——TRV1 文件无符号表，无法识别重写）；超窗 ValueError 诚实报错。"""
    toks = []
    slot = 0
    off = 0
    for w in words:
        if w < 0 or w >= MOD_L:
            raise ValueError(f"migrate: 字超出 40-trit 值域: {w}")
        if (w % 27) == LONG_OPCODE:
            toks.append({"word": w, "slot": slot, "slots": 2, "width": 8, "off": off})
            slot += 2
            off += 8
        else:
            toks.append({"word": w, "slot": slot, "slots": 1,
                         "width": c_word_width(w), "off": off})
            slot += 1
            off += toks[-1]["width"]
    slot_to_off = {t["slot"]: t["off"] for t in toks}

    def tgt_off(tgt_slot, what):
        if tgt_slot not in slot_to_off:
            raise ValueError(f"migrate: {what} 目标 slot {tgt_slot} 不是指令起点")
        return slot_to_off[tgt_slot]

    out = [t["word"] for t in toks]
    for j, t in enumerate(toks):
        w = t["word"]
        if (w % 27) == LONG_OPCODE:
            continue
        k = t["slot"]
        first = w % 243
        if first % 27 == 23:                       # TC：sf3/sf4/sf5 重编
            sf = (w // 27) % 9
            if sf == 5:                            # C-J/C-JAL：imm9 槽距→tryte 距
                reg_s = get_field(w, 5, 7)
                imm7 = get_field(w, 8, 14)
                imm9 = (reg_s // 3) + imm7 * 9
                delta = imm9 if imm9 <= 9841 else imm9 - 19683
                tgt = k + delta
                nd = tgt_off(tgt, "C-J") - t["off"]
                if not (-9841 <= nd <= 9841):
                    raise ValueError(f"migrate: C-J 超 imm9 slot{k} {nd}")
                nim = nd % 19683
                w2 = (w - (reg_s // 3) * (3 ** 6) - imm7 * (3 ** 8)
                        + (nim % 9) * (3 ** 6) + (nim // 9) * (3 ** 8))
                out[j] = w2
            elif sf in (3, 4):
                imm = get_field(w, 8, 14)
                delta = imm if imm <= 1093 else imm - 2187
                tgt = k + delta
                nd = tgt_off(tgt, "TC 分支") - t["off"]
                if not (-1093 <= nd <= 1093):
                    raise ValueError(f"migrate: TC 分支超 delta7 slot{k} {nd}")
                nim = nd % 2187
                out[j] = w - imm * (3 ** 8) + nim * (3 ** 8)
            continue
        d = decode(w)
        nm = d["inst"]
        if nm in ("BEQ", "BNE", "BLT", "BGE", "BLTU", "BGEU"):
            lo = get_field(w, 3, 6)
            hi = get_field(w, 17, 19)
            imm = hi * 81 + lo
            delta = imm if imm <= 1093 else imm - 2187
            tgt = k + delta
            nd = tgt_off(tgt, "分支") - t["off"]
            if not (-1093 <= nd <= 1093):
                raise ValueError(f"migrate: 分支超 delta7 slot{k} {nd}（TRV2 流制 B 型窗）")
            nim = nd % 2187
            out[j] = (w - hi * (3 ** 17) - lo * (3 ** 3)
                      + (nim // 81) * (3 ** 17) + (nim % 81) * (3 ** 3))
        elif nm == "JAL":
            imm = get_field(w, 7, 19)
            delta = imm if imm <= 797161 else imm - 1594323
            tgt = k + delta
            nd = tgt_off(tgt, "JAL") - t["off"]
            if not (-797161 <= nd <= 797161):
                raise ValueError(f"migrate: JAL 超 imm13 slot{k} {nd}")
            out[j] = w - imm * (3 ** 7) + (nd % 1594323) * (3 ** 7)
    return pack_stream(out)

def stream_offsets(trytes):
    """流 → 每条指令的 tryte 偏移表（PC→槽 bisect 用）。"""
    offs = []
    i = 0
    while i < len(trytes):
        offs.append(i)
        first = trytes[i] % 27
        i += 8 if first == 26 else (3 if first == 23 else 4)
    return offs
