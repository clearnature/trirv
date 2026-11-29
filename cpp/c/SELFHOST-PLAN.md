# 1.0 自举/三进制原生运行——可行性与原子计划（架构先行）

> 2026-11-29 立项勘察。0.1.x C 移植带已冻结（门禁 88 套）。
> 本文只定路线与分解；实现按版本推进。复现：
> `python3 tools/probe_selfhost.py`

## 0. 目标分层（避免把「自举」当单一开关）

| 层 | 定义 | 现状 |
|---|---|---|
| L0 宿主构建 | gcc/clang 构建 tricpp，产物 C 交 trirv_cc | ✅ 0.1.12 |
| L1 三进制构建 | tri-tcc+musl 把 tricpp 编成 TRV，VM 运行单命令 | ❌ 未开始 |
| L2 自译校验 | VM 上的 tricpp 转译 46 语料，产物与 L0 逐字节恒等 | ❌ |
| L3 自托管 | tricpp 编译 tricpp 自身（完整 libc/stdio） | ❌（可留 1.1） |

## 1. 可行性实测（探针矩阵）

**trirv_cc 路线（ARCHITECTURE 旧断言「trirv_cc 自举即可编」）：不成立。**
8 个最小构造里 4 个直接失败：`#define` 宏（undeclared identifier）、
文件级 `static` 函数/数组（expect ';'）、`unsigned long`、`__attribute__`；
且无 setjmp/longjmp、无 stdio 文件 API。当前 35 个 `cpp/c/*.c` 全部
无法被 trirv_cc 编译（逐文件实测）。→ 该路线需先扩编译器能力。

**tri-tcc 路线：可行，缺口可枚举。** `-nostdlib` 链接形态下
`#define/static/unsigned long/__attribute__/varargs/fn-ptr member`
全部通过；唯一硬缺口 **`__int128` 不支持**（type defaults to int）。

**运行面**：VM 具备 OPENAT/READ/LSEEK/CLOSE/FSTAT；crt 支持 argc/argv。
**libc 面**（仓内实现存在性）：fopen/fread/fseek/ftell/fclose/fprintf/
printf/snprintf/vsnprintf/strdup/perror/malloc/realloc/calloc 已有；
**缺 setjmp/longjmp、strtok_r、abort**。

## 2. 架构决策

- **D1 路线 = tri-tcc + musl（musl_pp/musl_tri 管线）**。trirv_cc 方言
  扩展不作为 1.0 前置；ARCHITECTURE 旧断言修正。
- **D2 解析器去 setjmp**（而非在 TriRV 实现 jmp_buf）。现状 setjmp
  只服务 `_try_tcall/_try_tspec` 两个前瞻试探；改为「错误标志 +
  返回 NULL + 游标恢复」显式传播。理由：TriRV 无 arch setjmp，汇编
  上下文保存风险高；显式传播可 host 侧先验收（46/46 零回归）。
- **D3 去 __int128**：字面量 3^45 值域判定改「逐位乘 3 累加 + 上限
  早期拒绝」，用 long long + 上限分段或 bignum_tri，不依赖 128 位。
- **D4 libc 缺口补齐按最小面**：setjmp 若 D2 落地则不需要；
  strtok_r/abort 自实现；stdio 只在 L2/L3 需要完整文件 API。
- **D5 构建形态**：musl_pp 预处理上游 musl 源 + musl_tri 手写层 +
  tri-tcc -nostdlib 单命令；tricpp 源码尽量零改动，改动集中
  `__int128`/setjmp 两处。

## 3. 原子版本

### 1.0.0 立项（本文 + ARCHITECTURE 修正）——本轮
验收：探针脚本可复现矩阵；旧断言修正；版本路线入档。

### 1.0.1 tri-tcc 编译矩阵红测试
- 生成 `tests/trirv_selfhost_compile.py`：逐 `cpp/c/*.c` 用 tri-tcc
  `-nostdlib -I …` 编译（含 musl bits/alltypes 头配置），输出每文件
  红/绿；当前预期全红或头文件缺失（可作 XFAIL 报告模式入册）。
- 目标：把「头文件配置 + 错误清单」变成可重复数字。
验收：套件输出矩阵；不以全绿为门槛（红是基线）。

### 1.0.2 去 setjmp 重构（host 侧）
- parser 试探恢复改为显式错误码/游标回退；删除 jmp_buf/P_try_* API。
- 验收：46/46 字节恒等 + 88 套零回归 + 模糊 500 零异常。

### 1.0.3 去 __int128（host 侧）
- 字面量 3^45 判定改可移植算法；test47c 边界双向锁定。
- 验收：同上 + test47c PASS。

### 1.0.4 libc 缺口与最小运行面
- strtok_r/abort（若仍需）；setjmp 已由 D2 移除；
  `--version/selftest-units/selftest-check` 在 VM 上可跑。
- 验收：tri-tcc 构建 tricpp.trv；VM `--version` 输出 0.1.9+；
  `selftest-units` 15/0。

### 1.0.5 L1 转译能力
- VM tricpp 转译 test01/06/11（含文件读写）；产物与 L0 逐字节恒等。
- 验收：3/3 byte-identical；stderr/stdout 契约一致。

### 1.0.6 L2 全量自译校验
- VM tricpp 转译 46 正例：与 L0 产物逐字节恒等 + 退出码一致；
  28 反例诊断类/码一致。
- 验收：46/46 + 74/74；可入册为 `trirv_selfhost_e2e.py`。

### 1.0.7 L3 自托管（可留 1.1）
- tricpp(VM) 编译 tricpp 源码 → 二次 TRV；与一次构建行为恒等。
- 依赖完整 stdio/动态内存；若成本过高，明确 1.1 里程碑。

## 4. 风险

| # | 风险 | 对策 |
|---|---|---|
| R1 | tri-tcc 对 tricpp 真实代码的 C 支持边界（大结构/长文件） | 1.0.1 逐文件矩阵先把边界数字钉住 |
| R2 | musl include 配置（bits/alltypes.h 生成） | 复用 libc-musl 管线；先固定最小头集 |
| R3 | setjmp 重构改变试探语义 | host 侧差分 46/46 + 变异模糊作为回归闸 |
| R4 | VM 步数/内存上限（大 TU 转译） | 1.0.5 起按规模分层；必要时调 max_steps/堆 |
| R5 | 虚拟盘文件路径/权限模型 | 先用仓库内相对路径与既有虚拟磁盘透传契约 |
| R6 | 自托管依赖编译器自身（鸡生蛋） | L3 用「一次构建产物编译源码」验证，不要求同源固定点 |

## 5. 首个会话执行单（1.0.1）

1. 跑 `tools/probe_selfhost.py` 存基线。
2. 解析 tri-tcc include 需求（musl bits/alltypes.h 从 musl_pp 管线生成
   或最小头集）。
3. 写 `tests/trirv_selfhost_compile.py`：逐文件编译矩阵（报告模式）。
4. 记录每文件首个错误（头缺失/方言/链接面分列）。
5. 提交 1.0.1（红测试入册，不阻断门禁）。
