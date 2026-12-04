# TriRV 自举架构、依赖图与验证体系（2026-12-02）

状态：设计文档（WIP 验收中）。与 `ACCEPTANCE_CRITERIA.md`、`docs/ADR-40-*`、
`docs/TCC-BACKEND-PLAN.md` §10 配套。

## 1. 目标与不变量

**目标**：在冻结构建协议下，guest tri-tcc 达成字节级代际不动点
（`stage2n ≡ stage3n`），并保持 TRV1 运行语义、ABI 与内存规范性。

**不变量（任何阶段都必须成立）**：

1. 写内存 tryte 恒在 0..242；读路径逐 tryte `%243`（ADR-40）。
2. 每个 TU 的 binary-int 方言独立判定，不跨 TU 泄漏
   （`tri_lang_mode_reset`）。
3. 浮点常量编码只取决于解析值：`tri_tf45_raw` 不依赖
   logl/powl/ln3/2^63 浮点字面量。
4. 同一编译器、同一输入、同一命令 → 字节一致输出。
5. 规范构建命令不包含临时 workaround；产物 SHA 入库。
6. 代码段只读；guest 不自修改代码（预解码/缓存的前提）。

## 2. 组件架构

```
宿主 (macOS ARM64, clang 23)
  └─ tinycc/trirv-tcc       宿主 tri-tcc（ELF/Mach-O 原生程序）
       └─ 编译 tcc.c + 7 guest 运行时库 → nc_vN.trv（guest 编译器镜像）

guest 编译器（TRV1，45-trit）
  tcc.c ONE_SOURCE
    ├─ tccpp.c     词法/预处理
    ├─ tccgen.c    语法/语义/代码生成（最大 TU）
    ├─ tccdbg.c
    ├─ tccasm.c
    ├─ tccelf.c    section/symbol/重定位表（上游框架）
    ├─ tccrun.c
    ├─ tri-gen.c   TriRV 指令发射/常量池/ABI
    └─ tri-link.c  TriRV 镜像构建/写出（自研链接层）
  + 运行时库：
    cc/trirv_bin.c        _BinInt 二进制语义（已做查表/原生算术优化）
    cc/trirv_guest_math.c strtold/powl/logl/setjmp/qsort 等
    cc/trirv_mem_bytes.c  1-tryte mem*
    cpp/c/port/tri_port_rt.c stdio
    cc/trirv_musl.c, cc/trirv_libc.c, syscall_shim.c

执行层
  vm/bin/trirv_vm       C VM（TRV1 槽制 + TRV2 流制；Inst 预译码）
  TRV1 writer           tri_build_image + tri_write_trv（当前自举路径）
  ET_REL writer         tri_write_elf（玩具级：仅 null+main，无重定位）
```

## 3. 依赖图

### 3.1 代际依赖（串行）

```
host clang/gcc
   → host tri-tcc
      → nc_v11 (guest compiler，身份 TF45 编码)
         → stage1p
            → stage2p   ← 已锁：stage1p ≡ stage2p
               → stage3p   ← 已锁：stage2p ≡ stage3p（双跑确定性）
判据：stage1p ≡ stage2p ≡ stage3p（字节级，SHA `7e2803e3…`）。
W 链（TF45 raw 修复 + 新 VM）：nc_v15 → stage1w → stage2w → stage3w，
三代 SHA `2c32ac40…` / 712,832 B；stage1w 363,600,812,766 步，
stage2w/3w 363,600,812,765 步（差 1 是 VM 引擎收尾计数，产物逐字节相同）。
历史 O 链 stage1o→stage2o 因 rodata 203 B + farith exit 1 已撤销。
```

### 3.2 构建期依赖（可并行单元）

```
tcc.c (ONE_SOURCE, 单 TU，含 tccpp/tccgen/...)
  └─ 不可在文件内切分；内部依赖顺序固定

独立 TU（理论上可并行编译，链接期才依赖）：
  cc/trirv_bin.c
  cc/trirv_guest_math.c
  cc/trirv_mem_bytes.c
  cpp/c/port/tri_port_rt.c
  cc/trirv_musl.c
  cc/trirv_libc.c
  cpp/c/port/syscall_shim.c
  以及（若关闭 ONE_SOURCE）：
  tccpp.c / tccgen.c / tccdbg.c / tccasm.c / tccelf.c / tccrun.c /
  tri-gen.c / tri-link.c

P2（2026-12-03）：`tri-tcc -c -o X.trvo` 现在输出 TRVOBJ 可重定位目标
（不需要 main；text/rodata/data/bss + 符号表 + JAL/LUI 补丁 + .rela），
`trirv-tcc -o prog.trv a.trvo b.trvo` 由 `tri_link_driver` 统一布局/解析/
回填。`.o` 仍保留既有 ELF ET_REL 检查产物。TCC 侧 `greloc` 桩未变
（TRVOBJ 不走 ELF 重定位表），Multi-TU 并行构建脚本尚待接入。
```

### 3.3 数据/控制依赖

```
trirv_bin.c ──所有 _BinInt 运算──→ tcc.c / 运行时库
tri-gen.c  ──TF45 编码/常量池──→ 所有 TU
tri-link.c ──TRV 镜像/补丁──→ stage 产物
VM         ──执行──→ 每个阶段
```

## 4. 数据驱动（manifest）

所有构建/验收参数从数据读取，不写死在脚本：

- `tools/selfhost_manifest.json`：构建 flags、源文件顺序、VM、步数上限、
  stage 列表、期望 SHA、测试矩阵。
- `build_selfhost.sh`（POSIX sh + jq）：manifest-driven 构建/比较/版本检查；
  精确输入产物缓存（`tmp/selfhost_cache/`）；内置 `lsof` 逐文件进度/built-in
  watch；不手写 flags。
- `Makefile`：唯一入口（`stage1/stage2/stage3/compare12/fixedpoint/check`），
  只负责路径与 stage 顺序；`--check` fail-fast。构建路径不依赖 Python。
- `tests/`：套件注册表 + 数据表（边界常量、ABI 组合、fuzz seed）。

原则：新增一个 stage/语料只改 JSON，不改 Python 控制流；所有
产物哈希、失败分类、门禁结果写回 `tmp/` 报告，不入源码。

## 5. TDD 开发流程

**红 → 绿 → 重构**，每个 bug 先写失败测试：

1. **单元层**：helper/编码器（`trirv_bin_runtime`、`float_vm_cvt`、
   `float_e2e`）——纯数据驱动，秒级。
2. **契约层**：ABI/多 TU/方言（`tri_tcc_e2e`、`binint_dialect`、
   `tcc_abi_e2e`）——编译+运行，秒级。
3. **差分层**：三方 oracle（宿主 clang vs nc_v11 vs stage1p）、
   双 VM 差分、C 语料 exit/stdout 字节比较。
4. **自举层**：nc_v11→stage1p→stage2p（固定点已锁），stage3p 双跑复核。
5. **验收层**：`ACCEPTANCE_CRITERIA.md` 七域；未全绿保持 WIP。

已用此流程定位的案例：FCVT.W.T 61→60、tf_add 零元、tf_cmp 负数、
`__bin_from_native` 无符号负判断、2.5 编码偏下。

## 6. 模糊测试

### 6.1 目标与 oracle

| 目标 | 输入 | Oracle |
|---|---|---|
| `_BinInt` helpers | 随机 a,b,n∈{8,16,32,64} | Python 大整数模 2^n |
| TF45 编码/解码 | 随机 double/十进制串 | `trirv_float.py` |
| VM 指令 | 随机合法编码/寄存器 | PyVM 双 VM 差分 |
| 编译器前端 | 随机 C 语料/变异 | clang 诊断类别/退出码 |
| 多 TU/方言 | 混合 `__TRIRV_NO_BINARY_INT__` 序列 | 单 TU 等价行为 |
| 空洞/取指 | 243..255 写入、非法编码 | ADR-40 契约（归一化/停机） |

### 6.2 分层

- **快速 fuzz（≤5s）**：binint 2000 例、TF45 500 例，进 pre-push。
- **夜间 fuzz（分钟级）**：VM 指令 10^5、C 变异 10^3、多 TU 组合。
- **里程碑 fuzz**：stage 链双跑 + 分段哈希。

### 6.3 失败处理

保留 seed、最小化输入、落 `tmp/fuzz/<target>/<seed>/`；修复后
seed 入固定回归表。fuzz 发现一律先写失败用例，再改实现。

## 7. 性能基线（2026-12-02）

| VM 构建 | farith 编译吞吐 |
|---|---|
| Apple clang 21（`/usr/bin/gcc` shim） | 87.9 MIPS |
| Homebrew clang 23 `-O3 -march=native` | 94.6 MIPS（峰值 ~100） |
| 真 GNU gcc | 本机未安装；不纳入当前基线 |

- VM 已在加载时预译码 `Inst`，TRV2 有 pc→si 缓存；**“预解码缓存”不是
  新增收益点**。
- 单进程 helper 优化已把 farith 步数 6.09B→1.52B（4.01×），墙钟
  80.2→15.1s（5.30×）。
- **200+ MIPS 不能靠换编译器**：需要超级指令融合、寄存器化 VM 状态、
  或 JIT；并行自举需要 ET_REL + 链接器，收益上限受 `tccgen.c` ≈39%
  占比约束（约 2.5×）。

### 7.1 原生 ARM64 对照基线（TinyCC mob，2026-12-02）

本机 Apple M2（Darwin 25.6.0 arm64，Homebrew clang 23.1.5），
TinyCC upstream/mob `0f004a08`。入口：

```
make native-selfhost          # ./build_native_selfhost.sh
make native-selfhost-clean    # 清输出后重跑
```

mob 用 detached worktree `tmp/native/tinycc-mob`，不切换/污染 TriRV
子模块的 `trirv` 分支。三代产物使用相同 basename（`s1/tcc`、
`s2/tcc`、`s3/tcc`），因为 macOS ad-hoc 代码签名标识是
`<basename>-<cdhash>`；换 basename 会只改签名字符串，误报不相等。

| 阶段 | 编译者 | real | user | sys | 大小 | SHA256 |
|---|---|---:|---:|---:|---:|---|
| stage0 | clang（clean make） | 2.05s | — | — | — | — |
| s1 | stage0 tcc | 0.05s | 0.02s | 0.01s | 586,928 B | `64354518…` |
| s2 | s1 tcc | 0.52s | 0.06s | 0.01s | 586,928 B | 同 s1 |
| s3 | s2 tcc | 0.44s | 0.06s | 0.01s | 586,928 B | 同 s1 |

判据：`cmp s1 s2`、`cmp s2 s3` 均 0 字节差异；`hello.c` 三代编译
运行均输出 `native-selfhost-ok`。**原生 ARM64 三段式固定点成立。**

对照：guest stage1p 单代 363.09B steps / 3485.8s；原生 s2 CPU 0.06s
≈ 58,000×，含 ad-hoc 签名的 wall 0.48s ≈ 7,300×。这是执行模型差距，
不是同一指令流的速度差，不能直接换算成 TriRV VM 的优化上限。

### 7.2 VM 端 NOPRUN 折叠（2026-12-02）

全量 profile 发现 prologue 20 槽预留区的 NOP 填充占动态步数 **27.8%**。
编译器侧 `JAL-over-padding` 虽在 farith 上步数 −25.5%，但 stage1q 在
link 期失败（空名 undefined symbol，布局敏感），已撤销。改用 VM 加载期
折叠：

- `-DTRIRV_NOPRUN` 构建；TRV1 加载时把连续 `ADDI x0,x0,0` 标成
  `OP_NOPRUN`，段内任意槽指向段尾；
- `v->steps` 仍按原架构步数累加（`steps += skip-1`，`NEXT` 再 +1），
  因此 `mtime`、`-m` 预算语义不变；
- 定时器/软中断待处理或会越过 `-m` 预算时退回逐条 NOP。

实测：

| 负载 | 基线 | NOPRUN | 变化 |
|---|---:|---:|---:|
| farith steps | 1,993,060,686 | 1,993,060,686 | 0 |
| farith 墙钟 | 20.15s | 17.10s | **-15.1%** |
| stage1 全量墙钟 | 3485.8s | **3023.5s** | **-13.3%** |
| stage1 steps | 363,091,884,797 | 363,091,884,797 | 0 |
| stage1 SHA | `7e2803e3…` | `7e2803e3…` | 相同 |

`stage1r` 与 `stage1p` code/seg0/seg1 全 0 字节差异，smoke 6/6。
NOPRUN 是运行时优化，不改变编译器输出，因此不改变固定点基线。

### 7.3 VM 端 LOADFAST（2026-12-02）

`-DTRIRV_LOADFAST`：`load_word_nl` 的 3 字节组先走“界内且全部 <243”
快路径，直接 `b0 + 243*b1 + 59049*b2`，无除法；洞字节 243..255 用
`b - 243` 归一化。`load_tryte` 同步。

实测（NOPRUN 之上）：

| 负载 | NOPRUN | NOPRUN+LOADFAST | 变化 |
|---|---:|---:|---:|
| farith 墙钟 | 17.36s | **15.77s** | **-9.2%** |
| stage1 全量墙钟 | 3023.5s | **2791.3s** | **-7.7%**（vs p 基线 **-19.9%**） |
| stage1 steps | 363,091,884,797 | 363,091,884,797 | 0 |
| stage1 SHA | `7e2803e3…` | `7e2803e3…` | 相同 |

`stage1s` 与 `stage1p` code/seg0/seg1 全 0 字节差异，smoke 6/6；
有效吞吐 104.16 → **130.08 MIPS**。

### 7.4 VM 端 ARITHFAST（2026-12-02）

操作数分布采样：

| 指令 | 窄值域命中率（farith） | 窄值域命中率（TCC 前 15B 步） |
|---|---:|---:|
| `MUL` 双操作数 <2^32 | 85.4% | 75.5% |
| `DIVU` 双操作数 <2^64 | 99.998% | 99.998% |
| `REMU` 双操作数 <2^64 | 98.82% | 97.95% |

`-DTRIRV_ARITHFAST`：

- `mul90_lo`：双操作数 <2^32 时直接 64-bit 乘，跳过 9× `divmod243`
  + 45× tryte MAC + 9× 打包；
- `divmod_word`：双幅值 <2^64 时直接 64-bit 除法。

实测：

| 负载 | LOADFAST | +ARITHFAST | 变化 |
|---|---:|---:|---:|
| farith 墙钟 | 16.01s | **14.33s** | **-10.5%** |
| stage1 全量墙钟 | 2791.3s | **2413.2s** | **-13.5%**（vs p 基线 **-30.8%**） |
| stage1 steps | 363,091,884,797 | 363,091,884,797 | 0 |
| stage1 SHA | `7e2803e3…` | `7e2803e3…` | 相同 |

`stage1t` 与 `stage1p` code/seg0/seg1 全 0 字节差异，smoke 6/6；
有效吞吐 **150.46 MIPS**。

### 7.5 初始化确定性探针（2026-12-02）

- Host：`trirv-tcc` 用 `-ftrivial-auto-var-init=zero` 与 `pattern`
  各构建一次，连续 5 轮编译 8 TU，产物都是 `nc_v11`（`691d0122…`）。
- Guest stack poison：`TRV_STACK_POISON=0` vs `0xAA` 全量自举
  `stage1u`：steps 同为 `363,091,884,797`，SHA 同为 `7e2803e3…`，
  smoke 6/6。farith 上 steps 相差 149（存在残留值影响控制流），
  但不影响最终产物。
- Guest heap poison：farith `0` vs `0xAA` steps/SHA 相同；
  全量 heap-poison 从 185B 快照续跑：363,091,893,121 steps，SHA
  `7e2803e3…`，code/seg 全 0 差异，smoke 6/6。同路径 baseline 快照
  续跑也是 **363,091,893,121 steps**，185B 的 pc/sp/regs 完全相同；
  因此 +8,324 是 snapshot-resume 计数差，不是 heap 残留影响。
  **heap poison 的控制流与 baseline 一致。**
- Host JAL 变体：`zero + JAL` 与默认 host 都产出 `2648b2c4…`，
  说明 q 失败是 guest 侧确定性 codegen 分歧，不是 host seed 随机。

### 7.6 Guest 级调试器（vm/trirv_vm.c）

默认零开销（`NEXT` 只多一个 predictable 分支）；按环境变量激活：

- `TRV_BREAK_AT=<steps>`：到指定架构步数停机；
- `TRV_BREAK_PC=<tryte>[,<tryte>...]`：到 guest PC（tryte 地址）停机；
- `TRV_DBG=1` + `/dev/tty`：交互命令；
- `TRV_DBG_CMDS="r;s 10;m 262144 32;c"`：脚本命令，不占 guest stdin；
- `TRV_STOP_AT=<steps>`：到点 `SIGSTOP`，可用 `lldb -p <pid>` attach 检查后
  `SIGCONT`。

命令：`c` 继续、`s [n]` 单步、`r` 寄存器、`p` PC/steps、`m addr len`
内存 tryte、`b addr` / `d addr` 断点、`q` 退出。调试构建仍可
`-DTRIRV_NOPRUN -DTRIRV_LOADFAST -DTRIRV_ARITHFAST`，与生产 VM 语义一致。

### 7.7 VM 快照 / 恢复

VM 状态可落盘，避免每次从 0 重放到断点：

```sh
TRV_SNAPSHOT_AT=185000000001 \
TRV_SNAPSHOT_OUT=tmp/probe/stage1.snap \
  ./tmp/probe/trirv_vm_snap -m 1500000000000 nc_v11.trv -- ...

TRV_RESUME=tmp/probe/stage1.snap \
  ./tmp/probe/trirv_vm_snap -m 1500000000000 nc_v11.trv -- ...
```

快照包含寄存器/freg/CSR、64MB guest 内存、输出/stdin、heap/stack/brk、
clock/RNG/中断状态，以及 **guest 打开文件表**（路径/flags/偏移；resume
时重开并 dup2 回原 fd 编号）。用 TRV 镜像的 prog_sig 校验，镜像不一致
拒绝恢复；共享/AMP 模式不支持。

已验证：

- farith 编译在 1B 步快照、resume 后产物 SHA 与直接编译完全一致；
- heap-poison 全量自举在 185B 快照、resume 到结束：产物 SHA 与 golden
  完全一致；同路径 baseline 续跑步数也相同，+8,324 是 resume 计数差；
- fib 1/10/100/500/999/1001 步快照恢复终态一致；
- **恰好 1000 步的 fib 快照仍有 off-by-path 异常，待查**，大任务请选
  断点前后相邻步或先小语料验证。

### 7.8 VM 端有符号操作数延迟 + 顺序取指快路（P3，2026-12-03）

两项都不改编译器和 guest 产物，只改 VM 热路径：

1. **延迟有符号转换**：旧 `NEXT` 对每条指令无条件算
   `a=s(reg[rs1]), b=s(reg[rs2])`。绝大多数指令（ADDI 44%、LW 20%、
   SW 13%、JAL/LUI 等）不用其中至少一个；ADDI/ADD/SUB 的语义是模
   `3^45`，可直接用规范字计算再 `u()`：
   `u(x+y)=u(a+b)`、`u(x-y)=u(a-b)`、`u(x+imm)=u(a+imm)`。
   只有 DIV/REM/分支/SLT/地址类 handler 在本地取 `s()`。
2. **顺序取指快路**：`NEXT` 原来每条指令都走 `cvm_fetch_slot(v)`
   （槽制检查 pc 对齐/界，流制二分/缓存）。新增 `next_si/next_pc`：
   指令提交后若 `pc_ == next_pc` 且 `next_si < nprog`，直接取
   `prog[next_si]`；分支/JAL/JALR/trap/NOPRUN 改变 pc 时才回退
   `cvm_fetch_slot`。

实测（farith 2.032B 步，NOPRUN+LOADFAST+ARITHFAST）：

| VM | 墙钟 | 吞吐 | 产物/步数 |
|---|---:|---:|---|
| 基线 | 14.75s | 137.8 MIPS | 一致 |
| +延迟有符号 | 14.02s | 145.0 MIPS（+5.2%） | 一致 |
| +顺序取指快路 | **12.60s** | **161.3 MIPS（+16.9%）** | 一致 |

另做 5B 步 TCC 前缀快照差分：延迟版与顺序取指版的 `TRV_SNAPSHOT_AT`
快照（含 64MB guest 内存、寄存器、堆栈、fd 表）**逐字节一致**，
pc=626880/sp=266131；flits 2.166B 步产物/SHA 也一致。

状态：源码已集成。stage2w（173.68 MIPS/2093.6s）与 stage3w
（166.43 MIPS/2184.7s，独立副本）产物均与 stage1w 逐字节相同；
5B 前缀快照逐字节一致。P3 两项在本轮 W 链上验收。

### 7.9 P2 TRVOBJ 多 TU 链接（2026-12-03）

对象格式（文本字节恒 0..242，guest 1-tryte char 可直读）：

```
TRVOBJ1
u32 数字编码：version=2 / nwords / text words / rolen / data / bss / common
/ roalign / dataalign / bssalign / commonalign / ...
SYMS: bind, sec(0 undef/1 text/2 ro/3 data/4 bss/5 common), value, size, name
PATCHES: text_off, kind(JAL/LUI), symid, addend, rd
RELOCS: sec, off, symid, addend, type
TRVE
```

链接器：14 槽前置块 + 对象 text；rodata/data/bss/common 按各对象
v2 段对齐字段放置（默认 9，可 72/144 等）；全局强符号重复/未定义
报错；local 按对象 id 解析（同名 static 不串）。
已验证 host 21 项套件；guest（nc_v23/stage1x）三 TU 含 binint 运行库
exit 8/42。**P2 固定点链（nc_v23→stage1x→stage2x）已锁（25d5bc1c…）。**

并行路径（2026-12-03）：`build_selfhost.sh --parallel --jobs 8` 将
17 个 TU（10 编译器 + 7 运行库）分别产出 `.trvo` 后统一链接；
`parallel1 ≡ parallel2 ≡ parallel3`（815,148 B / `dedc20b6…`），
单代墙钟 1233–1263s（单 TU 2093.6s，约 1.70×）。
`make parallel`（seed `nc_v25`）实测 1269.97s，产物同为 `dedc20b6…`；
并行入口已固化。

**2026-12-03 Phase S/V 后重跑**：seed `nc_v26`（741,135 B /
`ce87827b…`）→ parallel1（jobs8）815,900 B / `10cae833…`；
parallel2 与 parallel3 各自用 parallel1 并行编译（jobs4 并发）均为
815,900 B / `10cae833…`，三代逐字节相同。新镜像比旧链大 752 B，
来自 setjmp 调用点宏/运行库与 struct 变参代码；语义门禁 142/142。

**TF45 精确 add/mul 后（2026-12-03）**：seed `nc_v26` 重新并行编译，
`parallel1_fpfix ≡ parallel2_fpfix ≡ parallel3_fpfix` = 815,900 B /
`dd592cd7…`。与 Phase S/V 链 `10cae833…` 不同，因 guest 编译器常量
路径（100+0.5 等）现按整数精确舍入；新链三代仍逐字节固定。

**R2–R4 后（2026-12-04）**：seed `nc_v28`（743,749 B / `fcd5dfc8…`）→
`parallel1_r2r4 ≡ parallel2_r2r4 ≡ parallel3_r2r4` = **818,532 B /
`4ca3221d…`**。包含 TF45 div/sqrt/wide-gap、`_Alignas` 原始对齐、
TRVOBJ v2、`trirv_native` 函数级方言；三代固定点。

**R5–R6 后（2026-12-04）**：seed `nc_v29`（753,441 B / `89c7b374…`）→
`parallel1_r56 ≡ parallel2_r56 ≡ parallel3_r56` = **828,116 B /
`ecc0be61…`**。增量来自 `_BitInt(N≤64)` 精确宽域 + `_BinInt` 运行库、
ELF64 ET_REL 对象 writer/reader 与自定义 reloc；三代逐字节固定，
`trirv_three_way.py` 四列（clang/tri-tcc/nc_v29/parallel1_r56）10/10。

**VLA 后（2026-12-04）**：seed `nc_v30`（754,118 B / `b5b327e6…`）→
p1 `a33b5093…`（首代桥接，与 p2 仅差 3 字节 error-path 行号常量）→
`parallel2_vla ≡ parallel3_vla ≡ parallel4_vla` = **828,793 B /
`2867bd60…`**。新增 tri-tcc VLA（向上栈基址/栈顶分槽）；p2 起固定点。



### 7.10 Guest ABI Phase S/V（2026-12-03）

- **setjmp/longjmp**：`setjmp` 改为 `<setjmp.h>` 调用点宏，VM syscall
  5100 保存 x0..x31+PC；`longjmp` 函数触发 5101 恢复。普通包装函数会
  把 RA 指向包装层，已撤销。验收：简单往返 exit 7、16 层递归 + 32 字
  canary exit 42（每层含 double 局部、main 含 double 数组）；guest
  编译器错误路径（未声明符号）exit 1。
- **struct 变参**：调用方变参槽存结构体地址；`gen_va_arg` 先
  `ap += 9`，struct 类型再解引用槽内地址。修复了固定 scratch 自踩和
  “先解引用后前进”两个缺陷。混合 `int/struct P/long long/struct Q/int`
  全部正确；既有 int/long long/指针变参不回归。
- **malloc 压力**：32 seeds × 2000 次随机 malloc/realloc/free exit 0；
  旧“800 次挂死”探针的根因是 `n<18` 时未初始化 `p[1]` 却当 canary，
  非 allocator 缺陷。
- 套件：`tests/trirv_guest_abi_subset.py`（11 项：setjmp 3、varargs 4、
  qsort、malloc 2、24 层 include；每项双编译 SHA 一致 + 双执行），已入全量门禁。
- 详见 `docs/GUEST-ABI-PHASE-S-V.md`。

### 7.11 C11/C23 目标集探针（A3）

`tests/corpus/c11_c23/` + `tests/corpus/c11_c23/expectations.json` +
`tools/c11_c23_probe.py` + `tests/trirv_c11_c23.py`：

- 15 正例：`_Static_assert`、`_Generic`、`_Alignas` 语法、`_Alignof`、
  匿名 struct/union、柔性数组、指定初始化、复合字面量、`typeof`、
  `typeof_unqual`、`nullptr`、数字分隔符、二进制字面量、C23
  `bool/auto/constexpr/static_assert`、`_BitInt(5/4/…)/struct/sizeof`；
- 3 拒绝：`_Complex`、`_BitInt(65)`（N>64 明确拒绝）、`_Alignas` 降级；
- 目标限制：`_Alignas` 已按 TriRV 原始字节 + lcm 实现；`_BitInt(N≤64)`
  由 `_BinInt` 运行库承载，`N>64` 明确拒绝。

### 7.13 TF45 精确尾数算术（2026-12-03）

旧 `tf_mul`/`tf_add` 经宿主 double 处理 34-trit 尾数，2.0×8.0 的 raw
低 1 ulp，`(int)` 得 15 而比较器仍判等；guest 常量 `100.5` 也因
`100+0.5` 低 1 ulp。现 C `trirv_float.h` 与 Python oracle 同步改为
整数尾数精确乘/加 + round-to-nearest；小指数差整数对阶，>44 保留
double fallback。详见 `docs/TF45-EXACT-ARITH.md`。


### 7.14 R2/R3/R4：精确算术、alignas、trirv_native（2026-12-03）

- **TF45**：add 宽 gap/div/sqrt/cmp 全部整数化；`trirv_float_arith_fuzz`
  3000 组 add/sub/mul/div/sqrt/cmp 全对；详见 `docs/TF45-EXACT-ARITH.md`。
- **`_Alignas`**：`SymAttr.aligned_bytes` + lcm 布局；`section_add` 支持
  非 2^k；section base/TRVOBJ v2 段对齐；`03_alignas` + multi-TU 套件。
- **`trirv_native`**：函数体级 dialect 属性（token/FuncAttr/gen_function
  保存恢复）+ 原型/函数指针测试；`tests/trirv_tcc_native.py` 4/4。
- **C 三向差分**：`tests/trirv_three_way.py` / `tools/three_way_c.py`，
  clang/tri-tcc/nc_v27/自举列；TRVOBJ 运行库一次编译 + guest 源 TU
  链接，10 例 exit/stdout 全一致。
