"""TriRV PyVM 参考引擎（当前 TriRV40 子集可执行）。

- 数据宽度/寄存器数/word trytes 从 isa.targets 的 ProfileSpec 读取（当前 tri_rv40g）；
  指令编码/特权/扩展仍由 isa.py 的 40-trit 蓝本约束，完整多 Profile 参数化待后续。
- 32 个 40-trit 寄存器（4-trit 字段，对齐 RISC-V x0-x31）
- 指令内存按"指令槽"编址（简化：每条 20-trit 指令占 1 槽）
- 数据内存：byte(tryte) 编址，dict 存储
"""
import os
import sys
import time as _time_mod
import isa as isa
import float as tf
from collections import deque
from bisect import bisect_right

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), "..", ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

# 目标数据常量单一来源：isa/targets；当前 release 绑定默认目标 tri_rv40g。
from isa.targets import get_profile as _get_profile  # noqa: E402
from isa.misa import misa_value as _misa_value  # noqa: E402
from isa.platform import ACLINT_MTIME_BASE, ACLINT_MTIMECMP_BASE  # noqa: E402

_PROFILE = _get_profile("tri_rv40g")
XLEN = _PROFILE.xlen_trit
MOD = 3 ** XLEN
HALF = (MOD - 1) // 2
NREG = _PROFILE.nreg if _PROFILE.nreg is not None else 32
WORD_TRYTES = _PROFILE.word_trytes
MISA = _misa_value(_PROFILE)

# D-07 豁免集合（模块级只建一次）：S/B 的 rd 槽是立即数片段；CSR?I 的 rs1
# 是 uimm；ECALL/EBREAK/FENCE/MRET/WFI 不使用 rs1 寄存器。rd 的非寄存器槽
# 从 isa.INST 程序化派生，避免新增 S/B 指令时手补集合漏名（FSW.S 曾漏）。
_I_NO_RS1_REG = frozenset({
    "ECALL", "EBREAK", "FENCE", "FENCE.I", "MRET", "WFI",
    "CSRRWI", "CSRRSI", "CSRRCI",
    "CSRRWI.H", "CSRRSI.H", "CSRRCI.H",
})
_RD_NONREG = frozenset(n for n, spec in isa.INST.items() if spec[3] in ("S", "B"))

def s(v):            # 无符号 -> 有符号
    v %= MOD
    return v if v <= HALF else v - MOD
def u(v):            # 有符号 -> 无符号
    return v % MOD

# Syscall 编号（asm-generic / RISC-V Linux 约定，见 include/uapi/asm-generic/unistd.h）
SYS_GETCWD       = 17
SYS_OPENAT       = 56
SYS_UNLINK       = 87
SYS_RENAME       = 82
SYS_UNLINKAT     = 35
SYS_RENAMEAT     = 38
SYS_CLOSE        = 57
SYS_LSEEK        = 62
SYS_READ         = 63
SYS_WRITE        = 64
SYS_READV        = 65
SYS_WRITEV       = 66
SYS_FSTATAT      = 79
SYS_FSTAT        = 80
SYS_EXIT         = 93
SYS_EXIT_GROUP   = 94
SYS_SET_TID_ADDR = 96
SYS_FUTEX        = 98
SYS_CLOCK_GETTIME= 113
SYS_SCHED_YIELD  = 124
SYS_RT_SIGACTION = 134
SYS_RT_SIGPROCMASK=135
SYS_RT_SIGRETURN = 139
SYS_UNAME        = 160
SYS_GETPID       = 172
SYS_GETTID       = 178
# ---- TriRV 扩展区：8-bit 视图（octet <-> 双 tryte [lo=o%243, hi=o/243]）----
SYS_READ8        = 5000
SYS_WRITE8       = 5001
# ---- T11 AMP：mailbox + coreid（多实例协作，双 VM 同构；5000 扩展区）----
SYS_COREID       = 5010
SYS_MSEND        = 5011
SYS_MRECV        = 5012
SYS_MRECVW       = 5013                # ADR-23①：阻塞收（空邮箱挂起，被 msend 唤醒）
SYS_MIPI         = 5014                # ADR-23①：核间中断（CLINT MSIP 模型）
# AMP 共享页窗口：地址空间顶部固定 64 tryte（与 C VM 逐常量一致）。
# 调度 = 单步协作轮转 + 步间窗口同步（顺序一致性由调度器保证）。
MEMSZ = 1 << 26                         # 64 MB：自举 stage2 的 AST/代码生成峰值
AMP_SHARED_BASE  = MEMSZ - 64
AMP_SHARED_SZ    = 64
AMP_MBOX_SLOTS   = 8
AMP_MSG_MAX      = 64
SYS_MUNMAP       = 215
SYS_MMAP         = 222
SYS_MPROTECT     = 226
SYS_BRK          = 214
SYS_GETRANDOM    = 278

# 错误码（负返回值，Linux 约定 errno 取负）
EBADF = -9; ENOMEM = -12; EINVAL = -22; ENOSYS = -38; ENOENT = -2

SYS_NAME = {
    17: "getcwd", 56: "openat", 57: "close", 62: "lseek",
    63: "read", 64: "write", 65: "readv", 66: "writev",
    79: "newfstatat", 80: "fstat", 93: "exit", 94: "exit_group",
    96: "set_tid_address", 98: "futex", 113: "clock_gettime", 124: "sched_yield",
    134: "rt_sigaction", 135: "rt_sigprocmask", 139: "rt_sigreturn",
    160: "uname", 172: "getpid", 178: "gettid", 214: "brk",
    215: "munmap", 222: "mmap", 226: "mprotect", 278: "getrandom",
}

class StreamProg(list):
    """TRV2 容器加载器标记（3b.2 切默认配套）：流序指令词列表。
    VM.__init__ 据此自动选流制引擎——所有既有的 VM(prog, mem_init=…)
    构造点无需感知容器格式（对齐 CVM 侧 load_trv 由魔数定 packed）。"""


class VM:
    WORD_TRYTES = _PROFILE.word_trytes  # 当前 tri_rv40g = 8 tryte（每 tryte 5 trit）

    def __init__(self, program, mem_init=None, stdin=b"", argv=None, core_id=0, amp=None,
                 mem_size=None):
        # 0.1.21：默认内存统一为 MEMSZ（64 MiB）——堆基升到 32 MiB 后，
        # 4 MiB 默认会让 brk/malloc 全部越界。参考 VM 与 C VM 同 ABI；
        # 需要小内存的测试显式传 mem_size。
        if mem_size is None:
            mem_size = MEMSZ
        self.mem_size = mem_size
        self.regs = [0] * NREG
        # --- T11 AMP：核号 + 邮箱/共享窗枢纽（单实例 core_id=0, amp=None）---
        self.core_id = core_id
        self.amp = amp
        # --- TRV2 流制引擎（B1① 正式化）：packed=True 时 imem 为流序指令词
        #     数组，imem_offs 为各指令的 tryte 偏移表（PC→槽 bisect 解析）---
        self.packed = isinstance(program, StreamProg)   # 3b.2：容器标记自动选引擎
        self.imem_offs = None
        self._dcache = {}                # slot → decoded dict（decode 占 profile 53%）
        # F 扩展浮点寄存器堆：f0..f31，存 TF40 的 40-trit raw（= (sign,mant,exp3)
        # 分离表示的无损打包）。裸 double 会把指数卡在 3^646，违背全阶码模型；
        # raw 打包天然无损，算术时才 decompose → mant 进 FPU、exp3 走整数 → compose。
        self.freg = [0] * 32
        if self.packed:
            self.imem = list(program)         # 流制：一条长指令为一个 40-trit 元素
        else:
            # 槽制：长指令 40 trit 占两个连续 20-trit 槽（低半字 + 高半字）。
            # 以低 3 trit 的 opcode 26 判定长指令——全零寄存器/rm 的合法长指令
            # 数值可能 <3^20（例 FMADD.TF20 f0,f0,f0,f0 的 40-trit 值就是 26）。
            imem = []
            for w in program:
                if (w % 27) == isa.LONG_OPCODE:
                    if w >= isa.MOD_L:
                        raise ValueError("长指令超出 40-trit 值域")
                    imem.append(w % isa.MOD_W)
                    imem.append((w // isa.MOD_W) % isa.MOD_W)
                else:
                    imem.append(w)
            self.imem = imem
        if self.packed and self.imem_offs is None:
            # StreamProg 容器标记 → 偏移表就地重建（from_stream 路径构造后显式
            # 传入 trytes，不走这里——init 时 packed 仍为 False）
            self.imem_offs = isa.stream_offsets(isa.pack_stream(self.imem))
        # 统一内存：tryte 编址，每格存 1 tryte(0..242)；bytearray 容量足够
        self.mem = bytearray(mem_size)
        if mem_init:
            for addr, data in mem_init.items():
                for k, ch in enumerate(data):
                    if 0 <= addr + k < len(self.mem):
                        self.mem[addr + k] = ch % 243
        self.stdin = bytearray(stdin)         # read() 的输入源
        self.output = bytearray()             # write() 的输出（stdout）
        self.exit_code = 0
        # 0.1.21：栈 262144..16 MiB（自举编译器深递归），堆 16 MiB 起。
        # 旧堆基 512 KiB → 栈仅 256 KiB，深输入会踩堆静默破坏编译器状态。
        self.heap_base = 1 << 24              # 堆起始 tryte 地址（收缩下限）
        self.stack_limit = self.heap_base - (1 << 16)   # 栈耗尽安全带
        self.brk_ptr = self.heap_base         # brk 堆顶（内存中段）
        self.pc = 0
        self.halted = False
        self.steps = 0
        self.mcycle_off = 0                    # D-05 标准计数器写入偏移（相对 steps）
        self.minstret_off = 0
        self.regs[2] = 262144                  # sp: tryte 地址，向高地址增长（6.3b stdio 数据面扩容）
        self.syscalls = []                    # 记录 (号, a0, a1, a2) 历史
        # --- glibc 启动所需的最小进程状态 ---
        self.pid = 1                          # getpid() 返回值（单进程 VM）
        self.tid = 1                          # gettid() / set_tid_address()
        self.clear_tid_addr = 0               # set_tid_address 记录的清除地址
        self.mmap_ptr = mem_size - (1 << 16) # mmap 区域从高位向下分配，与 brk 反向
        self.clock_ns = 0                     # clock_gettime 单调时钟（每次 +1ms）
        self.rng_state = 0x12345678           # getrandom 确定性 PRNG 状态
        self.open_files = {}                  # fd -> 名称（openat 分配）
        self.next_fd = 3                      # 0/1/2 保留给 stdin/out/err
        # --- Zicsr + 特权态（最小集）---
        self.priv = 3                         # 当前特权级：0=U, 3=M；复位为 M（向后兼容）
        self.csr = {addr: 0 for addr in isa.CSR.values()}   # CSR 寄存器文件
        self.csr[isa.CSR["mstatus"]] = 0
        self.irq_timer = False                # 定时器中断挂起位（供测试/固件注入）
        self.irq_mipi = False                 # ADR-23①：核间软中断挂起位（mipi 5014 置位）
        # --- A 扩展：LR/SC 保留集（单线程 VM：记录地址 + 有效性）---
        self.lr_addr = -1
        self.lr_valid = False
        self.trap_log = []                    # (cause, from_pc, to_pc) 陷入历史
        # --- crt0 进程信息（零页固定地址，与 C VM 严格一致）---
        self._setup_argv(argv or [])

    def _store_word(self, addr, val):
        """写 1 个 40-trit 字 = 8 tryte，小端（低 tryte 在低地址）。"""
        val %= MOD
        if addr == ACLINT_MTIME_BASE:
            return                              # D-05：平台定时钟只读（私有超时语义）
        if addr == ACLINT_MTIMECMP_BASE:
            self.csr[isa.CSR["mtimecmp"]] = val
            return
        for i in range(self.WORD_TRYTES):
            t = (val // (3 ** (5 * i))) % 243   # 每 tryte = 5 trit, 0..242
            if 0 <= addr + i < len(self.mem):
                self.mem[addr + i] = t

    def _setup_argv(self, args):
        """零页：argc@0 argv数组地址@W envp@2W（W=WORD_TRYTES）；参数串在 mmap 区之下高地址带。
        与 vm.c 的 vm_init_ex 保持字节级一致（差分测试依赖）。
        注意：args 为空时【完全不写内存】—— 零页可能被数据段占用
        （wasm hello 的 data 段从 0 开始），写了会把段数据清掉。"""
        gargc = len(args)
        if gargc == 0:
            return
        base = self.mmap_ptr - 16
        W = self.WORD_TRYTES
        arr = ((base - (gargc + 1) * W) // W) * W
        self._store_word(0, gargc)
        self._store_word(W, arr)
        self._store_word(2 * W, 0)
        sp = ((arr - gargc * W * 12) // W) * W
        for i, s in enumerate(args):
            data = s.encode("latin1") if isinstance(s, str) else bytes(s)
            need = ((len(data) + 1 + W - 1) // W) * W  # 串+NUL，字对齐
            if sp - need < 262144:
                break
            sentry = sp - need                        # 先减后写：串占 [sentry,sp)
            self._store_word(arr + i * W, sentry)
            for k, ch in enumerate(data):
                self.mem[sentry + k] = ch % 243
            self.mem[sentry + len(data)] = 0
            sp = sentry
        self._store_word(arr + gargc * W, 0)     # argv[argc] = NULL

    # ---- 统一内存：按宽度读写（tryte 为单位）----
    def _load_word(self, addr):
        if addr == ACLINT_MTIME_BASE:
            return self.steps % MOD            # D-05 ACLINT MTIME（40-trit 平台适配）
        if addr == ACLINT_MTIMECMP_BASE:
            return self.csr.get(isa.CSR["mtimecmp"], 0) % MOD
        val = 0
        for i in range(self.WORD_TRYTES):
            t = self.mem[addr + i] if 0 <= addr + i < len(self.mem) else 0
            val += (t % 243) * (3 ** (5 * i))
        return val % MOD

    def _store_tryte(self, addr, val):
        if 0 <= addr < len(self.mem):
            self.mem[addr] = val % 243

    def _load_tryte(self, addr):
        return self.mem[addr] % 243 if 0 <= addr < len(self.mem) else 0

    def _overlap(self, addr, size, reserved):
        """写入 [addr,addr+size) 是否与保留字 [reserved,reserved+W) 重叠（W=WORD_TRYTES）。"""
        return (reserved >= 0 and addr < reserved + self.WORD_TRYTES
                and reserved < addr + size)

    # ---- Zicsr + 特权态辅助 ----
    def _csr_read(self, addr):
        """读 CSR：mtvec/mepc 等存的是 tryte 地址（指令 i 地址 = 4*i）；未知 CSR 返回 0。"""
        if addr == 0xF14:                     # mhartid（ADR-23②）：本核号，只读
            return self.core_id
        if addr == isa.CSR["misa"]:           # D-06：只读扩展发现（§11）
            return MISA
        if addr == isa.CSR["mcycle"]:
            return (self.steps + self.mcycle_off) % MOD
        if addr == isa.CSR["minstret"]:
            return (self.steps + self.minstret_off) % MOD
        if addr == isa.CSR["time"]:
            return self.steps % MOD            # time 只读
        if addr == isa.CSR["cycle"]:
            return (self.steps + self.mcycle_off) % MOD
        if addr == isa.CSR["instret"]:
            return (self.steps + self.minstret_off) % MOD
        if addr == isa.CSR["mtime"]:          # ADR-24：指令步进钟，只读（触发前=steps）
            return self.steps % MOD
        return self.csr.get(addr, 0)

    def _csr_write(self, addr, val):
        """写 CSR：只读位忽略；mtvec/mepc 为 tryte 地址，写入时规整到 4 的倍数。"""
        if addr not in self.csr:
            return                              # 未实现 CSR：写入忽略（RISC-V 允许）
        if addr == isa.CSR["misa"]:           # D-06：只读固定值，写忽略
            return
        if addr == isa.CSR["mcycle"]:
            self.mcycle_off = (u(val) - self.steps) % MOD
            return
        if addr == isa.CSR["minstret"]:
            self.minstret_off = (u(val) - self.steps) % MOD
            return
        if addr in (isa.CSR["mtime"], isa.CSR["time"], isa.CSR["cycle"], isa.CSR["instret"]):
            return                              # 步进钟只读（ADR-24）
        if addr == isa.CSR["mtvec"] or addr == isa.CSR["mepc"]:
            val = s(u(val))                     # 规整到有符号字
            if addr == isa.CSR["mepc"]:
                val = (val // 4) * 4            # mepc 4 对齐
            # mtvec 保留低 2 tryte 位作向量模式（0=direct 1=vectored，ADR-24）——
            # 旧实现这里把模式位对齐抹掉，批次 5 起原样存、派发时再拆
        self.csr[addr] = u(val) % MOD
        if addr == isa.CSR["mip"] and (u(val) & (1 << 7)):
            self.irq_timer = True               # 写 mip.MTIP -> 挂起定时器中断

    def _take_trap(self, cause, tval, from_pc):
        """同步/异步陷入：保存现场到 mepc/mcause/mtval，关中断，跳 mtvec。"""
        # mstatus: MPIE<-MIE; MIE<-0; MPP<-当前 priv
        old = self.csr[isa.CSR["mstatus"]]
        new = old & ~isa.MSTATUS_MIE
        if old & isa.MSTATUS_MIE:
            new |= isa.MSTATUS_MPIE
        new &= ~(0x3 << isa.MSTATUS_MPP_SHIFT)
        new |= (self.priv & 0x3) << isa.MSTATUS_MPP_SHIFT
        self.csr[isa.CSR["mstatus"]] = new % MOD
        self._csr_write(isa.CSR["mepc"], from_pc)
        self._csr_write(isa.CSR["mcause"], cause)
        self._csr_write(isa.CSR["mtval"], tval)
        self.priv = 3                           # 陷入总是进入 M 态
        mtvec_raw = s(self.csr[isa.CSR["mtvec"]])
        target = (mtvec_raw // 4) * 4           # 基址（低 2 tryte 位=模式位）
        if mtvec_raw & 1 and (cause & (1 << 63)):
            # ADR-24 向量模式：中断按 cause 低位散转（MTIMER→base+28、MSI→base+12，
            # 4 tryte/槽步距 = RISC-V 4 字节向量步距的三值对应）；异常落 base
            target = target + 4 * (cause & ~(1 << 63))
        if self.packed:
            self.pc = target if self._stream_slot(target) >= 0 else -1
            if self.pc < 0:
                self.halted = True              # mtvec 未命中指令起点：停机
        elif target % 4 == 0 and 0 <= target // 4 < len(self.imem):
            self.pc = target                    # mtvec 是 tryte 地址，//4 得指令槽
        else:
            self.halted = True                  # 未设置有效 trap 向量 -> 停机
        self.trap_log.append((s(u(cause)), from_pc, self.pc))

    def _exec_c(self, cd, old_pc):
        """TC 压缩格式执行（T10c-1 立基，T10e 数据拍板 v2 语义）。
        C 指令占满 4-tryte slot，但只用低 15 trit 编码。寄存器窗口 =
        isa.C_REGS（v2：t0-t2/s0/s1/a0-a2——代码生成热点寄存器对齐）。
        分支跳转基于 old_pc（与全宽口径一致）。"""
        sf = cd["subformat"]; rs = cd["reg_s"]; imm = cd["imm7"]
        _C_REGS = isa.C_REGS                     # v2 窗口 t0 t1 t2 s0 s1 a0 a1 a2
        rd = _C_REGS[rs % 8] if rs < 8 else 0
        if sf == 0:      # C-ADDI rd_s, rs1_s, imm4（t8-t10=rs1_s, t11-t14=imm4）
            r1 = _C_REGS[(imm % 27) % 8] if (imm % 27) < 8 else 0
            imm4 = (imm // 27) % 81
            if imm4 > 40: imm4 -= 81             # 4-trit 3 补码 ±40
            self.regs[rd] = u(s(self.regs[r1]) + imm4)
        # 坑实录（1.1）：sign_extend_imm 返回 40-trit 非负模值（负数 = 3^40−|x|），
        # 必须再过 s() 转回带符号才能参与地址/跳转算术。全宽分支带 s()，
        # 本函数三处曾漏——负跳距把 pc 变成 3^40 量级（do-while 压缩档
        # PyVM 停机实证，CVM 的 sx() 返回带符号故无恙）；帧偏移现为恒正
        # 未暴露，一并修。
        elif sf == 1:    # C-LWs r_s, off7（基址隐含 s0=帧指针，帧相对装载）
            addr = s(self.regs[8]) + s(isa.sign_extend_imm(imm))
            self.regs[rd] = self._load_word(addr)
        elif sf == 2:    # C-SWs r_s, off7（基址隐含 s0，帧相对存储）
            addr = s(self.regs[8]) + s(isa.sign_extend_imm(imm))
            self._store_word(addr, self.regs[rd])
        elif sf == 3:    # C-BEQ rs, imm7 → BEQ rs, zero, imm7（old_pc 相对；
                         #  流制 imm 已是 tryte delta，槽制为 slot delta ×4）
            if s(self.regs[rd]) == 0:
                self.pc = old_pc + (1 if self.packed else 4) * s(isa.sign_extend_imm(imm))
        elif sf == 4:    # C-BNE rs, imm7
            if s(self.regs[rd]) != 0:
                self.pc = old_pc + (1 if self.packed else 4) * s(isa.sign_extend_imm(imm))
        elif sf == 5:    # C-J/C-JAL（ADR-03）：t5=link（0=J→zero / 1=JAL→ra），
                         # t6-t14=imm9 跳转量（s9 ±9841；流制 tryte 距/槽制槽距）
            imm9 = (rs // 3) + imm * 9
            delta = imm9 if imm9 <= 9841 else imm9 - 19683
            pc_adv = 3 if self.packed else 4          # 本指令宽度（TC 流制 3 tryte）
            if cd["link"]:
                self.regs[1] = old_pc + pc_adv        # C-JAL：链接地址=下一条；
                                                      # link=0 不写（x0 硬连线，PyVM 无每步清零）
            self.pc = old_pc + (1 if self.packed else 4) * delta

    def _mret(self):
        """从 M 态 trap 返回：pc<-mepc, priv<-MPP, MIE<-MPIE, MPIE<-1, MPP<-U。"""
        mstatus = self.csr[isa.CSR["mstatus"]]
        self.priv = (mstatus >> isa.MSTATUS_MPP_SHIFT) & 0x3
        new = mstatus & ~(0x3 << isa.MSTATUS_MPP_SHIFT)   # MPP <- U(0)
        if mstatus & isa.MSTATUS_MPIE:
            new |= isa.MSTATUS_MIE
        else:
            new &= ~isa.MSTATUS_MIE
        new |= isa.MSTATUS_MPIE                          # MPIE <- 1
        self.csr[isa.CSR["mstatus"]] = new % MOD
        target = s(self.csr[isa.CSR["mepc"]])
        if self.packed:
            self.pc = target if self._stream_slot(target) >= 0 else -1
            if self.pc < 0:
                self.halted = True              # mepc 未命中指令起点：停机
        elif target % 4 == 0 and 0 <= target // 4 < len(self.imem):
            self.pc = target                    # mepc 是 tryte 地址，//4 得指令槽
        else:
            self.halted = True

    def _csr_op(self, name, rd, rs1, csr_addr):
        """CSRRW/RS/RC 及立即数版；返回写入 rd 的旧值。"""
        if rs1 is None:
            rs1 = 0
        old = self._csr_read(csr_addr) % MOD
        # 立即数版：rs1 字段即 uimm（3 trit，0..26）；否则取寄存器值
        src = rs1 if name.endswith("I") else (self.regs[rs1] % MOD if rs1 < NREG else 0)
        if name in ("CSRRW", "CSRRWI"):
            self._csr_write(csr_addr, src)
        elif name in ("CSRRS", "CSRRSI"):
            self._csr_write(csr_addr, old | src)
        elif name in ("CSRRC", "CSRRCI"):
            self._csr_write(csr_addr, old & ~src)
        self.regs[rd] = old % MOD

    # ---- 6.3b 虚拟磁盘（ADR-39/6.1 拍板：宿主沙箱目录透传）----
    # 沙箱口径：VM 进程 CWD 为根；拒绝绝对路径与 ".." 穿越；旗标翻译
    # （guest 用 Linux 数值，宿主 O_CREAT/O_EXCL/O_TRUNC/O_APPEND 数值不同）
    @staticmethod
    def _host_open_flags(g):
        h = g & 3                                   # O_ACCMODE 两宿同值
        if g & 64:   h |= os.O_CREAT
        if g & 128:  h |= os.O_EXCL
        if g & 512:  h |= os.O_TRUNC
        if g & 1024: h |= os.O_APPEND
        if g & 2048: h |= os.O_NONBLOCK
        return h
    def _vdisk_path(self, addr):
        out = bytearray()
        while True:
            if not (0 <= addr < len(self.mem)): return None
            t = self.mem[addr] % 243
            if t == 0: break
            out.append(t); addr += 1
            if len(out) > 4096: return None
        if not out: return None
        p = out.decode('latin-1')
        if p.startswith('/'): return None           # 绝对路径拒绝
        if '..' in p.replace('\\', '/').split('/'): return None  # 沙箱穿越拒绝
        return p

    def _syscall(self):
        """RISC-V 约定：a7(x17)=号，a0..a5(x10..x15)=参数，返回值写 a0。"""
        num = s(self.regs[17])
        a0, a1, a2 = s(self.regs[10]), s(self.regs[11]), s(self.regs[12])
        a3, a4, a5 = s(self.regs[13]), s(self.regs[14]), s(self.regs[15])
        # 兼容旧约定：a7=0 视为传统停机（无 syscall 号的老程序）
        if num == 0:
            self.halted = True
            return
        ret = 0
        if num == SYS_WRITE:
            # write(fd, buf, count) -> 写入 tryte 数；fd=1 stdout, fd=2 stderr
            if a2 < 0:
                ret = EINVAL                       # 畸形 count：与 C VM 统一返回 -EINVAL
            elif a0 >= 3 and 0 <= a1 < len(self.mem):
                # 6.3b 虚拟磁盘写：宿主 os.write 直通
                data = bytes(self.mem[a1:a1 + a2])
                ret = os.write(a0, data)
            elif a0 in (1, 2) and 0 <= a1 < len(self.mem):
                data = bytes(self.mem[a1:a1 + a2])
                self.output.extend(data)
                ret = len(data)
            else:
                ret = EBADF
        elif num == SYS_READ:
            # read(fd, buf, count)：从 stdin 取（仅 fd=0）。
            # 坑实录（评审 ARCH_PLAN_REVIEW A5，2026-11-24）：count<0 曾走
            # 负切片赋值——Python 切片赋值允许长度不等，chunk=stdin[:-|n|]
            # 非空，mem[a1:a1+n]=chunk 会把 guest 内存插长、地址整体后移。
            # CVM 同路径 (size_t) 负转巨大全量读入——两 VM 错法不同。
            # 统一口径：count<0 → -EINVAL（与 SYS_WRITE 一致）。
            if a2 < 0:
                ret = EINVAL
            elif a0 >= 3 and 0 <= a1 < len(self.mem):
                # 6.3b 虚拟磁盘读：宿主 os.read 直通（A5 口径 a2<0 已挡）
                data = os.read(a0, a2)
                n = min(len(data), len(self.mem) - a1)
                self.mem[a1:a1 + n] = data[:n]
                ret = n
            elif a0 == 0 and 0 <= a1 < len(self.mem):
                n = min(a2, len(self.stdin), len(self.mem) - a1)
                chunk = bytes(self.stdin[:n]); del self.stdin[:n]
                self.mem[a1:a1 + n] = chunk
                ret = n
            else:
                ret = 0               # EOF / 非法 fd
        elif num == SYS_READ8:
            # read8(fd, buf, n_octets)：每 octet 编 2 tryte [lo=o%243, hi=o/243]
            # 0.1.36：fd>=3 = sandbox 文件（与 write8 对称，二进制读通道）
            if a2 < 0:
                ret = EINVAL
            elif a0 == 0 and 0 <= a1 and a1 + 2 * a2 <= len(self.mem):
                n = min(a2, len(self.stdin))
                for i in range(n):
                    o = self.stdin[i]
                    self.mem[a1 + 2 * i] = o % 243
                    self.mem[a1 + 2 * i + 1] = o // 243
                del self.stdin[:n]
                ret = n
            elif a0 >= 3 and 0 <= a1 and a1 + 2 * a2 <= len(self.mem):
                try:
                    data = os.read(a0, a2)
                except OSError:
                    data = b""
                n = len(data)
                for i in range(n):
                    o = data[i]
                    self.mem[a1 + 2 * i] = o % 243
                    self.mem[a1 + 2 * i + 1] = o // 243
                ret = n
            else:
                ret = EBADF
        elif num == SYS_WRITE8:
            # write8(fd, buf, n_octets)：每 2 tryte [lo,hi] 解 1 octet
            # 0.1.20：fd>=3 = sandbox 文件（TRV 容器 octet 落盘）
            if a2 >= 0 and a0 in (1, 2) and 0 <= a1 and a1 + 2 * a2 <= len(self.mem):
                for i in range(a2):
                    lo = self.mem[a1 + 2 * i] % 243
                    hi = self.mem[a1 + 2 * i + 1] % 243
                    o = lo + 243 * hi
                    self.output.append(o & 0xFF)   # 视图契约：非法 hi 截断到 octet
                ret = a2
            elif a2 >= 0 and a0 >= 3 and 0 <= a1 and a1 + 2 * a2 <= len(self.mem):
                data = bytearray(a2)
                for i in range(a2):
                    lo = self.mem[a1 + 2 * i] % 243
                    hi = self.mem[a1 + 2 * i + 1] % 243
                    data[i] = (lo + 243 * hi) & 0xFF
                off = 0
                try:
                    while off < a2:
                        got = os.write(a0, bytes(data[off:]))
                        if got <= 0:
                            break
                        off += got
                    ret = off
                except OSError:
                    ret = off if off else -5
            else:
                ret = -9               # E_BADF
        elif num == SYS_COREID:
            # coreid()：本核号。单实例（amp=None）恒 0。
            ret = self.core_id
        elif num == SYS_MSEND:
            # msend(dst, buf, len) -> 0 | -3 无此核/自环 | -105 邮箱满 | -22 畸形
            hub = self.amp
            if hub is None:
                ret = -3
            elif a0 < 0 or a0 >= hub.ncores or a0 == self.core_id:
                ret = -3
            elif a2 < 0 or a2 > AMP_MSG_MAX:
                ret = -22
            elif len(hub.queues[a0]) >= AMP_MBOX_SLOTS:
                ret = -105
            elif not (0 <= a1 and a1 + a2 <= len(self.mem)):
                ret = -22               # buf 越界：不投递
            else:
                hub.queues[a0].append((self.core_id, bytes(self.mem[a1:a1 + a2])))
                if hub.blocked[a0]:
                    hub.blocked[a0] = False       # 唤醒 mrecvw 挂起核（消息先入队，FIFO 必中）
                ret = 0
        elif num == SYS_MRECV:
            # mrecv(src, buf, max) -> n | -2 空 | -22 畸形（src=-1 任意来源，
            # 保持 FIFO 序消费首个匹配）
            hub = self.amp
            if hub is None:
                ret = -2
            elif a2 < 0:
                ret = -22
            else:
                pick = -1
                for k, (srcid, data) in enumerate(hub.queues[self.core_id]):
                    if a0 < 0 or srcid == a0:
                        pick = k
                        break
                if pick < 0:
                    ret = -2
                elif not (0 <= a1 and a1 + a2 <= len(self.mem)):
                    ret = -22           # buf 越界：不消费消息
                else:
                    srcid, data = hub.queues[self.core_id][pick]
                    del hub.queues[self.core_id][pick]
                    n = min(len(data), a2)
                    self.mem[a1:a1 + n] = data[:n]
                    ret = n
        elif num == SYS_MRECVW:
            # mrecvw(src, buf, max)（ADR-23①）：mrecv 语义 + 空匹配挂起。
            # 挂起 = pc 回卷到本 ECALL（重执行即重试）+ hub.blocked 登记，
            # 返回 None → 本调用不写 a0（硬件阻塞 I/O 口径）。
            hub = self.amp
            if hub is None:
                ret = -2               # 单实例无枢纽：无唤醒源，诚实即时返回
            elif a2 < 0:
                ret = -22
            else:
                pick = -1
                for k, (srcid, data) in enumerate(hub.queues[self.core_id]):
                    if a0 < 0 or srcid == a0:
                        pick = k
                        break
                if pick < 0:
                    hub.blocked[self.core_id] = True
                    self.pc = self._ecall_pc      # 回卷：唤醒后重执行本 mrecvw
                    ret = None
                elif not (0 <= a1 and a1 + a2 <= len(self.mem)):
                    ret = -22           # buf 越界：不消费消息（有消息也不阻塞）
                else:
                    srcid, data = hub.queues[self.core_id][pick]
                    del hub.queues[self.core_id][pick]
                    n = min(len(data), a2)
                    self.mem[a1:a1 + n] = data[:n]
                    ret = n
        elif num == SYS_MIPI:
            # mipi(dst)（ADR-23①）→ 0 | -3 无此核/无枢纽：置目标核软中断挂起位
            # （CLINT MSIP 模型：MIE=1 时步末陷入 CAUSE_MSI，MIE=0 挂起待使能）
            hub = self.amp
            if hub is None or a0 < 0 or a0 >= hub.ncores:
                ret = -3
            else:
                hub.cores[a0].irq_mipi = True
                ret = 0
        elif num in (SYS_EXIT, SYS_EXIT_GROUP):
            # exit / exit_group：停机并记录退出码
            self.exit_code = a0 & 0xFF
            self.halted = True
            ret = a0
        elif num == SYS_BRK:
            # brk(0)=查询；brk(addr)=精确增长/收缩；越界返回旧堆顶。
            if a0 == 0:
                ret = self.brk_ptr
            elif self.heap_base <= a0 < self.mmap_ptr:
                self.brk_ptr = a0
                ret = a0
            else:
                ret = self.brk_ptr
        elif num == SYS_GETPID:
            ret = self.pid
        elif num == SYS_GETTID:
            ret = self.tid
        elif num == SYS_SET_TID_ADDR:
            # set_tid_address(ptr)：记录子进程退出时需清零的地址，返回 tid
            self.clear_tid_addr = a0
            ret = self.tid
        elif num == SYS_CLOCK_GETTIME:
            # clock_gettime(clk_id, timespec*)：写 sec(低字)+nsec(高字)，各 W=WORD_TRYTES(8) tryte
            # clk_id=0(CLOCK_REALTIME)→宿主 epoch；其余 clk_id 走 +1ms 单调钟(确定性)
            if a0 == 0 and 0 <= a1 < len(self.mem) - 2 * self.WORD_TRYTES:
                self._store_word(a1, int(_time_mod.time()))
                self._store_word(a1 + self.WORD_TRYTES, 0)
                ret = 0
            else:
                self.clock_ns += 1000000      # 每次推进 1 ms（单调、确定性）
                if 0 <= a1 < len(self.mem) - 2 * self.WORD_TRYTES:
                    self._store_word(a1, self.clock_ns // 1000000000)
                    self._store_word(a1 + self.WORD_TRYTES, self.clock_ns % 1000000000)
                    ret = 0
                else:
                    ret = EINVAL
        elif num == SYS_GETRANDOM:
            # getrandom(buf, count, flags)：xorshift32 PRNG，确定性，写 count tryte
            if 0 <= a0 < len(self.mem):
                # getrandom(buf=a0, count=a1, flags=a2)：count 在 a1
                n = min(a1, len(self.mem) - a0)
                for i in range(n):
                    x = self.rng_state
                    x ^= (x << 13) & 0xFFFFFFFF
                    x ^= x >> 17
                    x ^= (x << 5) & 0xFFFFFFFF
                    self.rng_state = x & 0xFFFFFFFF
                    self.mem[a0 + i] = self.rng_state % 243
                ret = n
            else:
                ret = EINVAL
        elif num == SYS_MMAP:
            # mmap(addr, len, prot, flags, fd, offset)：匿名映射，高位向下分配，字对齐
            length = ((a1 + self.WORD_TRYTES - 1) // self.WORD_TRYTES) * self.WORD_TRYTES
            addr = self.mmap_ptr - length
            if length > 0 and self.brk_ptr < addr:
                self.mmap_ptr = addr
                ret = addr
            else:
                ret = ENOMEM
        elif num == SYS_MUNMAP:
            ret = 0                   # 简化：不回收，单调 mmap 区（够 glibc 启动）
        elif num == SYS_MPROTECT:
            ret = 0                   # 简化：VM 无页保护
        elif num == SYS_FUTEX:
            # futex：单线程 VM 无需阻塞，直接返回 0（唤醒 0 个等待者）
            ret = 0
        elif num == SYS_SCHED_YIELD:
            ret = 0
        elif num == SYS_OPENAT:
            # 6.3b 虚拟磁盘：dirfd 忽略（AT_FDCWD 口径）；沙箱校验+旗标翻译
            pth = self._vdisk_path(a1)
            if pth is None:
                ret = -2               # ENOENT
            else:
                # OSError 捕获（宿主 os.open ENOENT 抛异常——CVM 口径 open<0
                # 返 -2，PyVM 必须同构捕获；漏捕获曾致 guest 崩溃实证）
                try:
                    ret = os.open(pth, self._host_open_flags(a2),
                                  0o644 if a2 & 64 else 0)
                except OSError:
                    ret = -2           # ENOENT
        elif num == SYS_CLOSE:
            # 6.3b：fd≥3 宿主 os.close（openat 已不再入 open_files——旧字典
            # 路径对 fd<3 保留 0 口径，与 CVM 同构）
            if a0 >= 3:
                try: os.close(a0); ret = 0
                except OSError: ret = -9  # EBADF
            else:
                ret = 0
        elif num == SYS_LSEEK:
            # 6.3b：fd≥3 宿主 lseek；whence=Linux 值（0/1/2 两宿同值）
            if a0 >= 3:
                try:
                    ret = os.lseek(a0, a1, a2)
                except OSError:
                    ret = -1
            else:
                ret = 0
        elif num in (SYS_FSTAT, SYS_FSTATAT):
            ret = 0                   # 简化：状态查询成功，大小/偏移 0
        elif num in (SYS_UNLINK, SYS_UNLINKAT):
            # 6.3b 虚拟磁盘删除：UNLINKAT a2=AT_REMOVEDIR(2048)→rmdir
            pth = self._vdisk_path(a0 if num == SYS_UNLINK else a1)
            if pth is None:
                ret = -2
            elif num == SYS_UNLINKAT and a2 & 2048:
                try: os.rmdir(pth); ret = 0
                except FileNotFoundError: ret = -2
                except OSError: ret = -1
            else:
                try: os.unlink(pth); ret = 0
                except FileNotFoundError: ret = -2
                except OSError: ret = -1
        elif num in (SYS_RENAME, SYS_RENAMEAT):
            # 6.3b 虚拟磁盘改名：RENAMEAT 参数序 (olddfd,old,newdfd,new)
            op = self._vdisk_path(a0 if num == SYS_RENAME else a1)
            np = self._vdisk_path(a1 if num == SYS_RENAME else a3)
            if op is None or np is None:
                ret = -2
            else:
                try: os.rename(op, np); ret = 0
                except FileNotFoundError: ret = -2
                except OSError: ret = -1
        elif num == SYS_UNAME:
            # uname(buf)：写机器名 "TriRV"（tryte 值），返回 0
            if 0 <= a0 < len(self.mem):
                for i, ch in enumerate(b"TriRV"):
                    self.mem[a0 + i] = ch % 243
                ret = 0
            else:
                ret = EINVAL
        elif num in (SYS_RT_SIGACTION, SYS_RT_SIGPROCMASK, SYS_RT_SIGRETURN,
                     SYS_GETCWD, SYS_READV, SYS_WRITEV):
            ret = 0                   # 信号/杂项：单线程 VM 接受但不产生异步行为
        else:
            ret = ENOSYS
        self.syscalls.append((num, a0, a1, a2))
        if ret is not None:
            self.regs[10] = u(ret)    # 返回值写回 a0（None=mrecvw 挂起，不写）

    @classmethod
    def from_stream(cls, trytes, **kw):
        """TRV2 流制构造（B1①）：tryte 流 → 流序指令词 + 偏移表。
        跳转立即数为 tryte delta（slot 制的 4*imm 迁移）；非法/未对齐
        目标 = 停机（诚实口径）。"""
        cpu = cls(StreamProg(isa.stream_to_words(trytes)), **kw)
        cpu.packed = True
        cpu.imem_offs = isa.stream_offsets(trytes)
        return cpu

    def _stream_slot(self, pc):
        """PC → 流内指令序号（必须精确命中指令起点；未命中 -1）。"""
        i = bisect_right(self.imem_offs, pc) - 1
        if i < 0 or i >= len(self.imem_offs) or self.imem_offs[i] != pc:
            return -1
        return i

    def step(self):
        # PC 是 tryte 地址：指令 i 位于地址 4*i（20 trit = 4 tryte）。
        # 非法 PC（负、非 4 对齐、越界）统一停机，避免负索引回绕或错位取指。
        if self.packed:
            i = self._stream_slot(self.pc)
            if self.halted or self.pc < 0 or i < 0:
                self.halted = True
                return
            inst = self.imem[i]
            old_pc = self.pc
            is_long = (inst % 27) == isa.LONG_OPCODE
            pc_adv = 8 if is_long else (3 if (inst % 243) % 27 == isa.TC_OPCODE else 4)
            self.pc = old_pc + pc_adv
            sc = 1                                # 流制：跳转 imm 已是 tryte delta
        else:
            if self.halted or self.pc < 0 or self.pc % 4 != 0 or self.pc >= 4 * len(self.imem):
                self.halted = True
                return
            w0 = self.imem[self.pc // 4]
            old_pc = self.pc
            is_long = (w0 % 27) == isa.LONG_OPCODE
            if is_long:
                if self.pc // 4 + 1 >= len(self.imem):
                    self._take_trap(isa.CAUSE_ILLEGAL, w0, old_pc)
                    self.steps += 1
                    return
                inst = w0 + (self.imem[self.pc // 4 + 1] % isa.MOD_W) * isa.MOD_W
                pc_adv = 8
            else:
                inst = w0
                pc_adv = 4
            self.pc = old_pc + pc_adv             # 短指令 4；长指令 8（ADR-63）
            sc = 4                                # 槽制：imm 为 slot delta，×4 成 tryte
        # ---- TC 压缩格式识别（T10c-1）：opcode 23 保留 → slot 内嵌 C 语义 ----
        if (not is_long) and (((inst % 243) % 27 == isa.TC_OPCODE) if self.packed
                              else (inst % 27) == isa.TC_OPCODE):
            ctry = [(inst // (243 ** i)) % 243 for i in range(3)]
            cd = isa.decode_c(ctry)
            if cd["subformat"] > 5:
                self._take_trap(isa.CAUSE_ILLEGAL, inst, old_pc)
                self.steps += 1
                return
            self._exec_c(cd, old_pc)
            self.steps += 1
            return
        _ck = self._dcache.get(inst)
        if _ck is None:
            _ck = isa.decode(inst)
            self._dcache[inst] = _ck
        d = _ck
        name = d["inst"]
        rd, rs1, rs2 = d["rd"], d["rs1"], d["rs2"]
        rs3 = d.get("rs3", 0)
        imm = d.get("imm", 0)

        if name is None:
            self._take_trap(isa.CAUSE_ILLEGAL, inst, old_pc)
            self.steps += 1
            return

        # D-07（v1.0 Bug 修复）：R/I/S/B 的合法寄存器字段 >=32 必须是非法指令，
        # 不能静默钳制到 x0 或越界访问。I 的 rs2、S/B 的 rd、U/J 的 rs1/rs2 是
        # 立即数片段；CSR 立即数版（CSR?I）的 rs1 是 uimm；ECALL/EBREAK/FENCE/
        # MRET/WFI 不使用 rs1 寄存器——这些都不按寄存器检查。
        fmt = isa.INST[name][3]
        rs1_is_reg = fmt in ("R", "S", "B") or (fmt == "I" and name not in _I_NO_RS1_REG)
        if ((rs1_is_reg and rs1 >= NREG) or
                (fmt in ("R", "S", "B") and rs2 >= NREG)):
            self._take_trap(isa.CAUSE_ILLEGAL, inst, old_pc)
            self.steps += 1
            return

        # ADR-35 补口（审计 2026-11-24）：rd 作寄存器的指令越 32 界 → 非法指令
        # 陷入（与 CVM fmt 条件同口径；原行为 IndexError 崩溃）。B/S 的 rd 槽是
        # 立即数片段（下方 rs1/rs2 钳制覆盖），豁免。
        if rd >= NREG and name not in _RD_NONREG:
            self._take_trap(isa.CAUSE_ILLEGAL, inst, old_pc)
            self.steps += 1
            return

        # rs1/rs2 字段在 I/U/J/S/B 格式里可能存的是立即数片段（>=32），
        # 不是合法寄存器索引。钳制到 0，避免越界；真正的操作数在各分支内按需读取。
        rs1 = rs1 if rs1 < NREG else 0
        rs2 = rs2 if rs2 < NREG else 0
        a = s(self.regs[rs1])
        b = s(self.regs[rs2])

        if name == "ADD":
            self.regs[rd] = u(a + b)
        elif name == "SUB":
            self.regs[rd] = u(a - b)
        elif name == "MUL":
            self.regs[rd] = u(a * b)
        elif name in ("MULH", "MULHSU", "MULHU"):
            # 80-trit 全乘积的高半（Python 大整数天然无溢出）。
            # 有符号操作数用 s() 解释；无符号操作数直接用 word (0..MOD-1)。
            av, bv = self.regs[rs1], self.regs[rs2]
            if name == "MULHU":
                prod = av * bv                      # 无 × 无
            elif name == "MULHSU":
                prod = s(av) * bv                   # 有 × 无
            else:
                prod = s(av) * s(bv)                # 有 × 有
            hi = prod // MOD                        # 向 3^40 取整的高半
            self.regs[rd] = u(hi)                   # 以 3 补码存回 word
        elif name == "DIV":
            if b == 0:                        # 0.1.1b 除零 trap（拍板）：
                self.exit_code = 136          #   exit=136（POSIX SIGFPE
                self.halted = True            #   128+8 惯例）+ 停机——
                return                        #   双 VM 一致定义故障
            q = abs(a) // abs(b)
            self.regs[rd] = u(q if (a >= 0) == (b >= 0) else -q)  # 向零取整
        elif name == "REM":
            if b == 0:                        # 0.1.1b 除零 trap
                self.exit_code = 136
                self.halted = True
                return
            q = abs(a) // abs(b)
            q = q if (a >= 0) == (b >= 0) else -q
            self.regs[rd] = u(a - q * b)
        elif name == "DIVU":
            av, bv = self.regs[rs1], self.regs[rs2]  # 无符号 word
            if bv == 0:                       # 0.1.1b 除零 trap
                self.exit_code = 136
                self.halted = True
                return
            self.regs[rd] = (av // bv) % MOD
        elif name == "REMU":
            av, bv = self.regs[rs1], self.regs[rs2]
            if bv == 0:                       # 0.1.1b 除零 trap
                self.exit_code = 136
                self.halted = True
                return
            self.regs[rd] = (av % bv) % MOD
        elif name == "ADDI":
            self.regs[rd] = u(a + s(isa.sign_extend_imm(imm)))
        elif name == "SLL":
            # 三进制左移 n 位 = 乘 3^n（移位量取 rs2 低 7 trit）
            sh = self.regs[rs2] % (3**7)
            self.regs[rd] = (self.regs[rs1] * pow(3, sh, MOD)) % MOD
        elif name == "SRL":
            sh = self.regs[rs2] % (3**7)
            self.regs[rd] = (self.regs[rs1] // pow(3, sh)) % MOD
        elif name == "SRA":
            # 算术右移：有符号值 / 3^sh，向零取整（与 DIV 及 C VM divmod_word 语义一致）。
            # sh >= XLEN 时商必为 0，提前收敛避免 3^sh 大数。
            sh = self.regs[rs2] % (3**7)
            av = s(self.regs[rs1])
            if sh >= XLEN:
                self.regs[rd] = 0
            else:
                q = abs(av) // (3 ** sh)
                self.regs[rd] = u(q if av >= 0 else -q)
        elif name == "SLT":
            self.regs[rd] = 1 if a < b else 0
        elif name == "SLTU":
            self.regs[rd] = 1 if self.regs[rs1] < self.regs[rs2] else 0
        elif name == "AND":
            self.regs[rd] = self._tritwise("min", self.regs[rs1], self.regs[rs2])
        elif name == "OR":
            self.regs[rd] = self._tritwise("max", self.regs[rs1], self.regs[rs2])
        elif name == "XOR":
            self.regs[rd] = self._tritwise("xor", self.regs[rs1], self.regs[rs2])
        elif name == "SLTI":
            self.regs[rd] = 1 if a < s(isa.sign_extend_imm(imm)) else 0
        elif name == "SLTIU":
            immu = isa.sign_extend_imm(imm) % MOD
            self.regs[rd] = 1 if self.regs[rs1] < immu else 0
        elif name == "XORI":
            self.regs[rd] = self._tritwise("xor", self.regs[rs1],
                                           isa.sign_extend_imm(imm) % MOD)
        elif name == "ORI":
            self.regs[rd] = self._tritwise("max", self.regs[rs1],
                                           isa.sign_extend_imm(imm) % MOD)
        elif name == "ANDI":
            self.regs[rd] = self._tritwise("min", self.regs[rs1],
                                           isa.sign_extend_imm(imm) % MOD)
        elif name == "SLLI":
            # 立即数左移：移位量取 imm 低 7 trit（无符号解释），乘 3^sh。
            sh = imm % (3**7)
            self.regs[rd] = (self.regs[rs1] * pow(3, sh, MOD)) % MOD
        elif name == "SRLI":
            sh = imm % (3**7)
            self.regs[rd] = (self.regs[rs1] // pow(3, sh)) % MOD
        elif name == "SRAI":
            sh = imm % (3**7)
            av = s(self.regs[rs1])
            if sh >= XLEN:
                self.regs[rd] = 0
            else:
                q = abs(av) // (3 ** sh)
                self.regs[rd] = u(q if av >= 0 else -q)
        elif name == "BEQ":
            if s(self.regs[rs1]) == s(self.regs[rs2]):
                self.pc = old_pc + sc * s(isa.sign_extend_imm(imm))
        elif name == "BNE":
            if s(self.regs[rs1]) != s(self.regs[rs2]):
                self.pc = old_pc + sc * s(isa.sign_extend_imm(imm))
        elif name == "BLT":
            if a < b:
                self.pc = old_pc + sc * s(isa.sign_extend_imm(imm))
        elif name == "BGE":
            if a >= b:
                self.pc = old_pc + sc * s(isa.sign_extend_imm(imm))
        elif name == "BLTU":
            if self.regs[rs1] < self.regs[rs2]:
                self.pc = old_pc + sc * s(isa.sign_extend_imm(imm))
        elif name == "BGEU":
            if self.regs[rs1] >= self.regs[rs2]:
                self.pc = old_pc + sc * s(isa.sign_extend_imm(imm))
        elif name == "SW":
            # 字存储：8 tryte（局部变量/栈/指针目标）
            addr = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            self._store_word(addr, self.regs[rs2])
            if self.lr_valid and self._overlap(addr, self.WORD_TRYTES, self.lr_addr): self.lr_valid = False
        elif name == "SB":
            # tryte 存储：1 tryte（char/字符串缓冲区）
            addr = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            self._store_tryte(addr, self.regs[rs2])
            if self.lr_valid and self._overlap(addr, 1, self.lr_addr): self.lr_valid = False
        elif name == "SH":
            # 半字 = 2 tryte
            addr = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            self._store_tryte(addr, self.regs[rs2])
            self._store_tryte(addr + 1, self.regs[rs2] // 243)
            if self.lr_valid and self._overlap(addr, 2, self.lr_addr): self.lr_valid = False
        elif name == "SW4":
            # 4-tryte 存储（__tint2 档）：低 20-trit 截断（mod 3^20）
            addr = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            w = self.regs[rs2]
            for k in range(4):
                self._store_tryte(addr + k, w // 243 ** k)
            if self.lr_valid and self._overlap(addr, 4, self.lr_addr): self.lr_valid = False
        elif name == "LW":
            addr = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            self.regs[rd] = self._load_word(addr)
        elif name in ("LB","LBU","LH","LHU"):
            # 与 RISC-V 完全一致：LB/LH 符号扩展，LBU/LHU 零扩展。
            # 5-trit tryte 的有符号范围是 -121..121（半阈值 (3^5-1)//2 = 121）；
            # 10-trit 半字是 -29524..29524（(3^10-1)//2 = 29524）。
            # char 本身无符号（RISC-V psABI 亦如此），故编译器对 char 用 LBU，
            # 只有 signed char 才用 LB。
            addr = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            if name in ("LB","LBU"):
                t = self._load_tryte(addr)         # 0..242，1 tryte = 5 trit
                if name == "LBU":
                    self.regs[rd] = u(t)
                else:
                    self.regs[rd] = u(t - 243 if t > 121 else t)
            else:  # LH / LHU = 2 tryte = 10 trit
                lo = self._load_tryte(addr)
                hi = self._load_tryte(addr + 1)
                t = lo + hi * 243                   # 0..59048
                if name == "LHU":
                    self.regs[rd] = u(t)
                else:
                    self.regs[rd] = u(t - 59049 if t > 29524 else t)
        elif name == "LW4":
            # 4-tryte = 20-trit 装载（__tint2 档）：半阈值 (3^20-1)//2 符号扩展
            addr = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            t = 0
            for k in range(3, -1, -1):
                t = t * 243 + self._load_tryte(addr + k)
            self.regs[rd] = u(t - 3 ** 20 if t > (3 ** 20 - 1) // 2 else t)
        elif name == "TMAX":
            self.regs[rd] = self._tritwise("max", self.regs[rs1], self.regs[rs2])
        elif name == "TMIN":
            self.regs[rd] = self._tritwise("min", self.regs[rs1], self.regs[rs2])
        elif name == "TNOT":
            self.regs[rd] = self._tritwise("not", self.regs[rs1], 0)
        elif name == "LIT0":
            # Post literal x^0：逐 trit 2−t（Kleene ¬，词级 ≡ TNOT；§6.1）
            self.regs[rd] = self._tritwise("not", self.regs[rs1], 0)
        elif name in ("LIT1", "LIT2"):
            # Post literal x^a 循环：逐 trit (t+a) mod 3
            self.regs[rd] = self._tritwise("lit1" if name == "LIT1" else "lit2",
                                           self.regs[rs1], 0)
        elif name == "TAND":
            self.regs[rd] = self._tritwise("min", self.regs[rs1], self.regs[rs2])
        elif name == "TOR":
            self.regs[rd] = self._tritwise("max", self.regs[rs1], self.regs[rs2])
        elif name == "TNEG":
            self.regs[rd] = u(-s(self.regs[rs1]))       # 3 补码取负
        elif name == "TSEXT":
            # 取 rs1 低 5 trit（1 tryte）按 3 补码符号扩展到 40 trit。
            # 低 5 trit 无符号值 t∈[0,242]，半阈值 (3^5-1)//2=121；t>121 视为负 (t-243)。
            t5 = self.regs[rs1] % (3 ** 5)
            sv = t5 if t5 <= 121 else t5 - 243
            self.regs[rd] = u(sv)
        elif name == "TPACK":
            # 低 5 trit -> 1 byte (0..255)，与方案 C 打包一致
            t = [ (self.regs[rs1] // 3**i) % 3 for i in range(5) ]
            bnum = sum(t[i] * 3**i for i in range(5))   # 0..242
            self.regs[rd] = (((bnum * 256) + 242) // 243) % 256
        elif name == "TUNPACK":
            # byte -> 低 5 trit；解包从高位出，需按 d4..d0 反向加权
            byte = self.regs[rs1] % 256
            b, res = byte, 0
            digs = []
            for i in range(5):
                b = b * 3
                digs.append(b >> 8)     # 依次为 d4,d3,d2,d1,d0 (高位在前)
                b &= 0xFF
            for j, d in enumerate(digs):
                res += d * 3**(4 - j)   # d4->3^4, d0->3^0
            self.regs[rd] = res
        elif name in ("LRW", "SCW", "AMOADD", "AMOSWAP", "AMOAND", "AMOOR", "AMOXOR",
                      "AMOMIN", "AMOMAX", "AMOMINU", "AMOMAXU"):
            # A 扩展：原子内存操作。rs1=地址寄存器，rs2=源值（LR 忽略），rd=返回值。
            addr = s(self.regs[rs1])
            if name == "LRW":
                self.regs[rd] = self._load_word(addr)
                self.lr_addr, self.lr_valid = addr, True
            elif name == "SCW":
                if self.lr_valid and self.lr_addr == addr:
                    self._store_word(addr, self.regs[rs2])
                    self.regs[rd] = 0
                else:
                    self.regs[rd] = 1
                self.lr_valid = False              # SC 无论成败都清除保留
            else:
                old = self._load_word(addr)
                src = self.regs[rs2]
                if name == "AMOADD":  new = u(s(old) + s(src))
                elif name == "AMOSWAP": new = src
                elif name == "AMOAND":  new = self._tritwise("min", old, src)
                elif name == "AMOOR":   new = self._tritwise("max", old, src)
                elif name == "AMOXOR":  new = self._tritwise("xor", old, src)
                elif name == "AMOMIN":  new = u(min(s(old), s(src)))
                elif name == "AMOMAX":  new = u(max(s(old), s(src)))
                elif name == "AMOMINU": new = min(old, src)
                else:                   new = max(old, src)           # AMOMAXU
                self._store_word(addr, new)
                self.regs[rd] = old                # 返回旧值
                self.lr_valid = False              # AMO 成功破坏其他核的保留(单核自清)
        elif name == "JALR":
            self.regs[rd] = old_pc + pc_adv       # 返回地址 = 下一条指令起点（流制 3/4、槽制 4）
            # 目标 = rs1(tryte 地址) + imm(tryte 偏移)，向下对齐到 4（对标 RISC-V 清低位）
            tgt = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            if self.packed:
                # 流制严格口径：目标必须精确命中指令起点（未命中=停机——
                # 槽制的 //4*4 向下取整会把垃圾目标静默跳到错误指令，
                # 流制密度下错位更隐蔽，诚实停机优于错码）
                self.pc = tgt if self._stream_slot(tgt) >= 0 else -1
                if self.pc < 0:
                    self.halted = True
            else:
                self.pc = (tgt // 4) * 4
        elif name == "LUI":
            self.regs[rd] = u(imm * (3 ** 7))   # imm13 左移 7 trit
        elif name == "AUIPC":
            # 高位立即数 + 当前 PC（PC 为 tryte 地址，加数同为 tryte 偏移）
            self.regs[rd] = u(old_pc + imm * (3 ** 7))
        elif name == "JAL":
            self.regs[rd] = old_pc + pc_adv       # 返回地址 = 下一条指令起点（流制 3/4、槽制 4）
            self.pc = old_pc + sc * s(isa.sign_extend_imm(imm, 13))
        elif name == "ECALL":
            # M 态 ECALL 直连 syscall（向后兼容）；U 态 ECALL 陷入 trap
            if self.priv == 3:
                self._ecall_pc = old_pc          # mrecvw 挂起回卷锚点（ADR-23①）
                self._syscall()
            else:
                self._take_trap(isa.CAUSE_ECALL_U, 0, old_pc)
        elif name == "EBREAK":
            self._take_trap(3, 0, old_pc)      # 断点异常
        elif name in ("CSRRW", "CSRRS", "CSRRC", "CSRRWI", "CSRRSI", "CSRRCI"):
            if not isa.csr_topology_ok(imm):
                self._take_trap(isa.CAUSE_ILLEGAL, 0, old_pc)   # ADR-64：CSR 原始域外/ECC 冗余区
                self.steps += 1
                return
            self._csr_op(name, rd, rs1, imm)   # imm = CSR 地址
        elif name.endswith(".H") and name[:-2] in ("CSRRW", "CSRRS", "CSRRC",
                                                   "CSRRWI", "CSRRSI", "CSRRCI"):
            # CSR 高区（ADR-06）：地址 = imm7 + 2187；未实现 CSR 读 0 写忽略（dict.get 语义）
            _csr_addr = imm + 2187
            if not isa.csr_topology_ok(_csr_addr):
                self._take_trap(isa.CAUSE_ILLEGAL, 0, old_pc)   # ADR-64：CSR 原始域外/ECC 冗余区
                self.steps += 1
                return
            self._csr_op(name[:-2], rd, rs1, _csr_addr)
        elif name == "MRET":
            self._mret()
        elif name == "WFI":
            pass                               # 等待中断：VM 中为提示，中断在步末检查
        elif name in ("FENCE", "FENCE.I"):
            pass                               # 内存屏障（ADR-05：FENCE.I 同为 NOP）
        elif name in ("FLW", "FSW", "FLW.S", "FSW.S"):
            # F 边界转换：内存 40-trit raw ↔ freg。offset 是 tryte 地址偏移。
            # FLW/FSW 只原样搬运 raw（不解释格式），两档共用；档位由后续算术指令的
            # funct2 决定。.S 变体（funct 0/2）与 .D（funct 1/3）在此无语义差别。
            addr = s(self.regs[rs1]) + s(isa.sign_extend_imm(imm))
            if name.startswith("FLW"):
                self.freg[rd] = self._load_word(addr) % MOD
            else:
                self._store_word(addr, self.freg[rs2] % MOD)
                if self.lr_valid and self._overlap(addr, self.WORD_TRYTES, self.lr_addr):
                    self.lr_valid = False
        elif name in ("FADD", "FSUB", "FMUL", "FDIV", "FSQRT",
                      "FADD.S", "FSUB.S", "FMUL.S", "FDIV.S", "FSQRT.S"):
            # 档位：带 .S 后缀或 funct2==0 → TF20，否则 TF40。
            fmt = tf.TF20 if (name.endswith(".S") or d.get("funct2", 1) == 0) else tf.TF40
            base = name.split(".")[0]
            av, bv = self.freg[rs1] % MOD, self.freg[rs2] % MOD
            if base == "FADD":
                r = tf.f_add(av, bv, fmt)
            elif base == "FSUB":
                r = tf.f_add(av, bv, fmt, subtract=True)
            elif base == "FMUL":
                r = tf.f_mul(av, bv, fmt)
            elif base == "FDIV":
                r = tf.f_div(av, bv, fmt)
            else:
                r = tf.f_sqrt(av, fmt)
            self.freg[rd] = r % MOD
        elif d.get("long"):
            fmt = tf.TF20 if d.get("prec", 0) == 0 else tf.TF40
            self.freg[rd] = tf.f_fma(self.freg[rs1], self.freg[rs2], self.freg[rs3],
                                     fmt, d.get("rm", 0), d.get("var", 0)) % MOD
        elif name in ("FEQ", "FLT", "FLE", "FEQ.S", "FLT.S", "FLE.S"):
            fmt = tf.TF40 if d.get("funct2", 1) == 1 else tf.TF20
            opn = {"FEQ": "eq", "FLT": "lt", "FLE": "le"}[name.split(".")[0]]
            self.regs[rd] = tf.f_cmp(self.freg[rs1] % MOD, self.freg[rs2] % MOD,
                                     fmt, opn)
        elif name in ("FCVT.W", "FCVT.W.T", "FCVT.F"):
            # 整数 ↔ 浮点（TF40）：FCVT.W rd=freg→整数写 rd（round-to-nearest）；
            # FCVT.W.T 向零截断（rtz，C 的 (int) cast / wasm trunc 语义）；
            # FCVT.F 整数 rs1→freg[rd]
            if name == "FCVT.W":
                self.regs[rd] = u(round(tf.TF40.decode(self.freg[rs1] % MOD)))
            elif name == "FCVT.W.T":
                self.regs[rd] = u(int(tf.TF40.decode(self.freg[rs1] % MOD)))  # int() = 向零截断
            else:
                self.freg[rd] = tf.TF40.encode(float(s(self.regs[rs1]))) % MOD
        else:
            raise RuntimeError(f"未实现指令: {name}")

        # ADR-24：CLINT deadline——mtime 步进钟 ≥ mtimecmp 时挂起 MTIP，
        # 触发后 mtimecmp 解除武装（诚实重装语义：固件须显式写新 deadline）
        if (not self.halted) and (self.csr[isa.CSR["mstatus"]] & isa.MSTATUS_MIE):
            _cmp = s(u(self.csr.get(isa.CSR["mtimecmp"], 0)))
            if _cmp > 0 and self.steps >= _cmp:
                self.csr[isa.CSR["mtimecmp"]] = 0
                self.irq_timer = True
        # 异步中断检查：MIE=1 且定时器挂起 -> 陷入（在指令提交后、下一条之前）
        if (not self.halted) and self.irq_timer and (self.csr[isa.CSR["mstatus"]] & isa.MSTATUS_MIE):
            self.irq_timer = False
            self._take_trap(isa.CAUSE_MTIMER, 0, self.pc)
        # ADR-23①：核间软中断（mipi）——同款步末检查；MIE=0 时挂起位保持
        if (not self.halted) and self.irq_mipi and (self.csr[isa.CSR["mstatus"]] & isa.MSTATUS_MIE):
            self.irq_mipi = False
            self._take_trap(isa.CAUSE_MSI, 0, self.pc)
        # x0 硬连零：任何指令尝试写 x0 都不生效（RISC-V 语义）
        self.regs[0] = 0
        self.steps += 1

    def _tritwise(self, op, x, y):
        """逐 trit 三值运算。三进制寄存器里**没有二进制位**，所以 AND/OR/XOR
        只能是逐 trit 的：AND=min、OR=max、XOR=(a+b) mod 3。
        min/max 与 TAND/TOR 同义（RISC-V 兼容名 + 三值逻辑名）。"""
        res = 0
        p = 1
        for _ in range(XLEN):
            x, dx = divmod(x, 3)
            y, dy = divmod(y, 3)
            if op == "max":
                d = dx if dx > dy else dy
            elif op == "min":
                d = dx if dx < dy else dy
            elif op == "not":
                d = 2 - dx
            elif op == "lit1":
                d = (dx + 1) % 3
            elif op == "lit2":
                d = (dx + 2) % 3
            else:                                   # xor：逐 trit 模 3 相加
                d = (dx + dy) % 3
            res += d * p
            p *= 3
        return res

    def run(self, max_steps=10000, trace=False):
        # 栈守卫只在 sp 从合法栈区起步时武装：编译产物 sp 恒为 262144，
        # 而裸 ISA 测试会把 x2 当普通数据寄存器预装任意值（如 MULH(-1,2)
        # 的 -1 → 3^40-1），不能误判为栈溢出。
        sp_armed = 262144 <= self.regs[2] < self.stack_limit
        while not self.halted and self.steps < max_steps:
            if sp_armed and self.regs[2] >= self.stack_limit:
                sys.stderr.write(
                    f"[TriRV] 栈溢出：sp={self.regs[2]} 越过上限 "
                    f"{self.stack_limit}（栈区耗尽；exit=135）\n")
                self.exit_code = 135
                self.halted = True
                break
            if trace:
                pc = self.pc
                idx = (self._stream_slot(pc)
                       if self.packed else (pc // 4 if pc % 4 == 0 else -1))
                d = isa.decode(self.imem[idx]) if 0 <= idx < len(self.imem) else {}
                print(f"  pc={pc:3d}/{idx:2d} {d.get('inst','?'):8s} " +
                      " ".join(f"x{i}={s(self.regs[i])}" for i in range(1, 8)))
            self.step()
        return self


def prog():
    """程序：计算 1+2+3+4+5，存 x10；再算 TMAX(x10, 20) 存 x11；ECALL 退出。"""
    e = isa.encode
    p = []
    p.append(e("ADDI", rd=1, rs1=0, imm=0))    # x1 = 0  累加器
    p.append(e("ADDI", rd=2, rs1=0, imm=1))    # x2 = 1  步长
    p.append(e("ADDI", rd=3, rs1=0, imm=5))    # x3 = 5  计数
    # 循环: x1 += x2; x3 -= 1; if x3 != 0 goto loop(-2)
    p.append(e("ADD",  rd=1, rs1=1, rs2=2))    # x1 += x2
    p.append(e("ADDI", rd=3, rs1=3, imm=3**7-1))  # x3 -= 1 (imm=-1)
    p.append(e("BNE",  rs1=3, rs2=0, imm=3**7-2)) # if x3!=0 goto pc-2
    p.append(e("ADDI", rd=10, rs1=1, imm=0))   # x10 = x1 (结果 5)
    p.append(e("ADDI", rd=4, rs1=0, imm=20))   # x4 = 20
    p.append(e("TMAX", rd=11, rs1=10, rs2=4))  # x11 = TMAX(x10, x4)
    p.append(e("ECALL"))
    return p


if __name__ == "__main__":
    print("=== TriRV VM 求和程序 ===")
    vm = VM(prog()).run(trace=True)
    print("=== 结果 ===")
    print(f"  累加和 x10 = {s(vm.regs[10])}  (期望 5)")
    print(f"  TMAX x11  = {vm.tritwise_str(vm.regs[11]) if hasattr(vm,'tritwise_str') else isa.trit_str(vm.regs[11],40)}")
    print(f"  执行步数 = {vm.steps}")
    assert s(vm.regs[10]) == 5, "累加结果错误"
    print("  ✓ 断言通过")


# ---------------------------------------------------------------------------
# T11 AMP：多实例协作运行器（mailbox + 共享页窗口）
# ---------------------------------------------------------------------------
class AmpHub:
    """AMP 枢纽：每核一条 FIFO 邮箱（元素 = (src_core, bytes)）+ 共享窗镜像。

    共享窗的权威副本在各核 mem 的 [AMP_SHARED_BASE, +AMP_SHARED_SZ) 区间，
    hub.shared 仅作调度器同步的目的镜像（与 C VM 语义逐常量一致）。"""
    def __init__(self, ncores):
        self.ncores = ncores
        self.queues = [deque() for _ in range(ncores)]
        self.shared = bytearray(AMP_SHARED_SZ)
        # ADR-23①：mrecvw 挂起位（msend 唤醒）+ 核反引用（mipi 置位）+ 死锁旗
        self.blocked = [False] * ncores
        self.cores = None                    # run_amp 注入
        self.deadlocked = False


def run_amp(prog, ncores, mem_init=None, stdin=b"", argv=None, max_steps=300000):
    """协作式轮转 AMP：每核每次执行一条指令，步间同步共享窗（步进核 → 其余核）。

    单步轮转保证顺序一致性——契约测试可复现；真硬件并行窗口属 B3 SMP 范畴。
    返回 (cores, hub)；core i 停机后跳过。"""
    hub = AmpHub(ncores)
    cores = [VM(prog, mem_init=mem_init, stdin=stdin, argv=argv, core_id=i, amp=hub)
             for i in range(ncores)]
    hub.cores = cores
    steps = 0
    while any(not c.halted for c in cores) and steps < max_steps:
        for i, c in enumerate(cores):
            if c.halted or hub.blocked[i]:
                continue
            if c.regs[2] >= c.stack_limit:
                sys.stderr.write(
                    f"[TriRV] 核{i} 栈溢出：sp={c.regs[2]} 越过上限 "
                    f"{c.stack_limit}（栈区耗尽；exit=135）\n")
                c.exit_code = 135
                c.halted = True
                continue
            c.step()
            steps += 1
            w = bytes(c.mem[AMP_SHARED_BASE:AMP_SHARED_BASE + AMP_SHARED_SZ])
            hub.shared[:] = w
            for j, o in enumerate(cores):
                if j != i:
                    o.mem[AMP_SHARED_BASE:AMP_SHARED_BASE + AMP_SHARED_SZ] = w
            if all(cc.halted for cc in cores):
                break
        # ADR-23①：全体存活核都挂在 mrecvw 上 = 死锁，诚实停机
        alive = [j for j, c in enumerate(cores) if not c.halted]
        if alive and all(hub.blocked[j] for j in alive):
            hub.deadlocked = True
            for j in alive:
                cores[j].halted = True
            break
    return cores, hub
