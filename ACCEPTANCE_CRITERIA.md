# TriRV 工程验收标准（ACCEPTANCE CRITERIA）

状态：**生效中（WIP）**。在七个验收域全部达标前，T6b 自举及任何相关版本号
必须保持 `WIP`；任一硬红线不满足即 **Release Blocker**，不得以“某个输入能跑通”
替代全局不变性证明。

日期：2026-12-02
适用范围：tri-tcc T6b 自举（guest tri-tcc 编译自身并达成代际固定点）、
TriRV C 工具链与 guest 运行时。

---

## 一、完成定义与一票否决红线

**完成定义（Definition of Done）**：目标架构上的自举编译器（`stage2n`）
在冻结的构建协议下达成**字节级数学不动点**，且其编译产出的测试语料、
标准库组件及自身源码，在功能输出、内存规范性与 ABI 契约上与参考实现一致。

**一票否决（Hard Veto）**：

1. `stage2n` 与 `stage3n` 存在任何字节差异；
2. 同一规范构建命令连续运行两次，产物 SHA-256 不一致；
3. 规范构建命令仍依赖未归档的临时绕过宏（如 `TRV_NO_PREDEFS`、`TRV_MAIN0`）；
4. 自举过程中向内存写入非规范 tryte（243..255）；
5. 分段 diff 存在“未知来源差异”（无法映射到已记录的表示边界）。

---

## 二、七大验收域

### 域 1：自举数学不动点与构建确定性

| 验收项 | 量化判据 | 证据 |
|---|---|---|
| 构建协议冻结 | 唯一入口 **`build_selfhost.sh` / `make stage2`** 锁定参数、运行时库清单、宏定义、链接顺序；flags/源顺序只来自 `tools/selfhost_manifest.json`，禁止手写；构建期零源码修改 | 脚本 + manifest + 哈希清单入库 |
| Guest 代际不动点 | `stage1n → stage2n → stage3n` 全链 exit 0，且 `SHA256(stage2n) == SHA256(stage3n)` | 两代产物 SHA-256 日志 |
| 双跑绝对确定性 | 两个独立干净目录、同命令从 `stage1n` 构建 `stage2n_a/b`，SHA 相同 | 排除时间戳/随机堆地址/未清零填充 |
| 分段差异归因 | `stage2n vs stage3n` 全段差异 0；`nc_v9 vs stage1n`、`stage1n vs stage2n` 每处差异映射到已记录表示边界（如 host binary128 vs TF45 的 1-ULP 字面量舍入） | 结构化 diff 报告，零未知差异 |

### 域 2：三向差分语义等价性

以 `宿主原生编译器（clang/gcc）` vs `宿主交叉种子（nc_v9）` vs
`自举产物（stage2n）` 三向比对，不以单个 exit code 为验收：

- 现有全部门禁 **0 FAIL**；任何 `XFAIL` 必须绑定明确非阻塞问题编号，
  且不得落在核心 C89/C99 基线语法、C11 实用子集、C23 目标集（按
  `tinycc/C23-SUPPORT.md`，部分实现）或 ABI/运行时基础库。
- 独立 C89/C99/C11 语料（`c-testsuite` / `gcc.c-torture/execute` 标准 C 子集，
  ≥150 用例）+ C23 目标集子集（`-std=c23`，按 `C23-SUPPORT.md` 判定；
  tri-tcc 支持 VLA；`_BitInt` 仅 tri-tcc N≤64；位域、`_Complex`
  仍明确排除；trirv_cc 主路线不含 VLA/`_BitInt`/位域/`_Complex`）；
  注意：当前自举命令默认 `cversion=199901`，C23 自举需显式 `-std=c23`，
  属独立实验档，不混入本轮固定点基线。：`stage2n` 编译产物在 C VM 上的 **exit code、stdout/stderr
  字节流**与宿主原生执行 100% 一致。
- 真实多文件负载：`stage2n` 独立编译 busybox 与 `solver/` 求解器，
  端到端输出与参考解一致。

### 域 3：TinyCC 自举运行时语义矩阵

| 子系统 | 关键路径 | 强制边界用例 |
|---|---|---|
| 浮点解析/格式化 (`strtold`/`snprintf`) | 词法浮点、诊断、汇编输出 | 往返覆盖次正规、`-0.0`、`2^32`、`2^63`、`2^64`、`2^96`、`1e-300`、`1e300`、NaN、±Inf；多代重编码零漂移 |
| `setjmp/longjmp` | 语法错误恢复、深递归展开 | ≥16 层调用帧（含局部数组与活跃浮点/整型寄存器）后 longjmp，SP/调用者保存寄存器零损坏（已入 `trirv_guest_abi_subset`） |
| `va_list` | `snprintf`、`tcc_error`、`cstr_printf` | 向上栈 ABI 下混传 char/int/long long/double/指针/奇数字长结构体，连续读 ≥12 参数无偏移（当前已覆盖 int/struct/long long 混合；12 参数与 double 仍待补） |
| `malloc/realloc/qsort` | 符号表扩容、Token 缓冲、重定位排序 | ≥1e5 次随机尺寸分配/释放交替；自定义结构体 qsort 回调稳定性（32×2000 + 1×100000 随机分配、64 元素 struct qsort 回调均已入册） |
| 文件 I/O/路径 | 多层 `#include`、目标文件写出 | ≥16 层嵌套 include、跨目录相对路径、>256KB 源文件分块读写零截断 |

### 域 4：多编译单元、链接器与重定位闭环

1. **Multi-TU 与单 TU 等价**：将 TCC 拆为 ≥8 个 `.c`（libtcc/tccpp/tccgen/
   tccelf/tccasm/tccrun/tri-gen/tri-link），由 `stage2n` 独立编译为
   `.trvo`/ET_REL 后静态链接；行为与 `-DONE_SOURCE=1` 产物一致。
2. **跨 TU 状态隔离**：单进程连续编译多文件，交替 `__TRIRV_NO_BINARY_INT__`、
   `#pragma pack(1/2/4/8)`、同名 static、匿名标签，后续 TU 宽度/对齐/符号名
   不受污染。
3. **大体积重定位/松弛**：代码段 >256KB 的远距前向/后向分支、全局函数指针表
   重定位、`.bss` 零初始化。
4. **前置能力**：tri-tcc `-c` 必须输出带重定位的对象；多对象链接器可用。
   当前 `tri_build_image` 仍要求 `main`/解析符号，`greloc` 为桩——此项为
   Multi-TU 的 Release Blocker。

### 域 5：ABI 契约与三进制内存边界（ADR-40 合规）

- 调用约定矩阵：≥8 整型参数、≥8 浮点参数、栈溢出参数、奇数字长结构体
  （1/3/5/7/9/17 trytes）按值传参与返回。
- 跨方言函数指针互调：`__attribute__((trirv_native))` 已实现函数体级
  方言（直接调用/原型传播/函数指针/模式不泄漏 4 项，
  `tests/trirv_tcc_native.py`，含跨 TU 定义/调用者 5 项）。
- ADR-40 审计：`TRV_AUDIT_CANONICAL=1` **已实现**（`da11572`，243..255
  注入、exit125、200 例 fuzz、audit guest 编译零触发）；剩余发布动作是在
  一次完整 `stage2n` 编译上归档零触发报告。

### 域 6：Workaround 清零与跨宿主可移植守卫

1. `TRV_NO_PREDEFS`、`TRV_MAIN0` 等临时宏必须从规范自举命令彻底移除；
   确属架构必需者（每 TU 方言重置、内建类型）须转为正式语言/ABI 契约并入档。
2. `tri_tf45_raw` 宿主路径合入 `#if LDBL_MANT_DIG < 106` 拦截，或
   `__uint128_t` 精确回退；Linux x86_64（80-bit）/Windows（64-bit）不得
   静默产生漂移常量池。

### 域 7：分层门禁固化与工程治理

- **日常门禁（≤90s）**：纳入 5–10s Mini-Selfhost 压力套件：单进程编译
  6–8 个混合 TU + 双跑 SHA 一致 + 边界浮点 + `setjmp`/`va_list` +
  跨 TU 方言重置。
- **里程碑门禁**：`stage1n→stage2n→stage3n` 固定点 + 三向差分语料 +
  `TRV_AUDIT_CANONICAL=1` 审计报告归档后，才可移除 `WIP`。
- **已知边界声明**：文档明确支持边界（本轮固定点=TRV1 槽制；TRV2 流制
  松弛独立验证；宿主平台矩阵）。

---

## 三、stage1n 产出后的执行检查单

按硬性顺序推进，任一步失败原地止损，不盲目启动下一代：

1. **归档分段哈希**：`SHA256(stage1n)` + `nc_v9 vs stage1n` 的
   `.text/.rodata/.data` 分段 diff；确认 `.rodata` 浮点常量漂移消失。
2. **前置契约检查**：`stage1n` 编译并运行 farith、边界字面量
   （`2.5/2^63/2^64/2^96/1e-300/1e300`）、`setjmp`/`va_list` 压力、
   跨 TU 方言交替用例。
3. **固定点锁定**：前置全绿后，同一冻结命令 `stage1n→stage2n`、
   `stage2n→stage3n`；唯一判据 `SHA256(stage2n) == SHA256(stage3n)`。
4. **解冻与治理项**：锁定后依次合入 LDBL 精确 host 编码、Mini-Selfhost
   套件、ADR-40 空洞/取指单测、Multi-TU 并行自举脚本，按七大域逐项签字。

---

## 四、当前状态快照（2026-12-03 07:00，W 链 stage1w ≡ stage2w ≡ stage3w 已锁；P2 链复验中）

已具备：

- **固定点（P 链）**：宿主种子 `nc_v11` 712,756 B；`stage1p` / `stage2p`
  均为 712,756 B，SHA256 均为
  `7e2803e39997fdd7d9e0b4b72fdd41d94f123e09ee81abe2343ec39cd97a8ae7`。
  `stage1p`：363,091,884,797 steps / 3485.8s / 104.16 MIPS / exit 0；
  `stage2p`：同一 363,091,884,797 steps / 3547.7s / 102.34 MIPS / exit 0。
  `selfhost_diff.py stage1p stage2p`：code、seg0、seg1 全部 0 字节差异；
  smoke 6/6（farith=7, flits=0, a9=45, a12=78, sret=34, va=55）。
- **历史链（O 链，已判定）**：`stage1o` 365,939,201,464 steps / 3705.1s /
  714,644 B，code 与 `nc_v10` 相同、rodata 差 42 B；`stage2o` 无效
  （rodata 差 203 B、farith exit 1、smoke 5/6），已从固定点门移除。
- **形式双跑证据已收**：`stage3p` 363,091,884,797 steps / 3665.2s /
  99.07 MIPS / exit 0，SHA256 同为 `7e2803e3…`；`stage2p ≡ stage3p`
  code/seg0/seg1 全 0 字节差异，smoke 6/6。三代
  `stage1p ≡ stage2p ≡ stage3p` 全部字节相等。
- `TRV_NO_PREDEFS`/`TRV_MAIN0` 已在主路径移除（仅历史文档提及）。
- 新 `tri_tf45_raw`（无 libm 依赖）+ 每 TU `tri_lang_mode_reset()`。
- **W 链（2026-12-03，P1 大浮点 + P3 VM）**：种子 `nc_v15` 712,832 B /
  `eac16d72…`；`stage1w/stage2w/stage3w` 均 712,832 B / SHA `2c32ac40…`，
  code/seg0/seg1 0 字节差异。stage1w 363,600,812,766 steps/3607.1s；
  stage2w 363,600,812,765 steps/2093.6s/173.68 MIPS；stage3w 同 steps/
  2184.7s/166.43 MIPS（独立副本）。smoke：stage1w/2w 6/6。
  VM 新快路：farith 137.8→161.3 MIPS（+16.9%）；5B 前缀快照逐字节一致。
- **P2（TRVOBJ 多 TU）**：`-c -o X.trvo` 目标输出与 `.trvo` 链接模式已实现；
  host 21 项套件全绿；guest（nc_v23/stage1x）三 TU 含 binint 运行库
  exit 8/42；stage1x 并行编 main/util/bin 三对象后链接 exit 42。
  nc_v23→stage1x≡stage2x≡stage3x 已锁（740,285 B / 25d5bc1c… /
  379,570,176,120 steps；stage3x 2162.4s/175.53 MIPS）；P2 固定点闭环。
- **P2 并行多 TU（2026-12-04 VLA 收口）**：`make parallel`（17 TU/jobs=8，
  `-DONE_SOURCE=0 -fno-common`）当前链
  `parallel2_vla≡parallel3_vla≡parallel4_vla` = **828,793 B /
  `2867bd60…`**；seed=`nc_v30`（754,118 B / `b5b327e6…`），p1 首代
  桥接 `a33b5093…`（与 p2 差 3 字节 error-path 行号常量），p2 起固定。
  R5–R6 链 `parallel1_r56`（828,116 B / `ecc0be61…`）归档；本代增量
  为 tri-tcc VLA（向上栈基址/栈顶分槽）。
- **全量门禁（2026-12-04 P1.5 Type* 视图）**：152 套，152 PASS /
  0 XFAIL / 0 FAIL / 0 TIMEOUT；本次 full 297.6s（含 Type ADT 1 套 +
  布局模糊 80 结构 + typedef/声明 6 项 + AST Type* 一致性；VLA 148 套热/冷基线保留）。含 host TF45 精确 40 例 +
  代数 anchors + c-testsuite 196+24 分类 + guest ABI 11 项 +
  C11/C23 15+3 + TF45 算术 fuzz 3000 对 + C 三向 10 例 + trirv_native
  5 项 + `_BitInt` 5 项 + VLA 12 项 + ELF ET_REL 闭环。T6b 快速探针已 PASS。

未达标（Release Blocker）：

- 域 1：`stage1p ≡ stage2p ≡ stage3p` 已锁，形式双跑确定性已收；
  其余第三方语料/双跑目录证据未全量归档。
- 域 2：c-testsuite 期望表已入册（196 PASS + 24 分类）；C11/C23 目标集
  15 正例 + 3 拒绝（`tests/trirv_c11_c23.py`）；新增 C 三向差分
  `tests/trirv_three_way.py`（clang/tri-tcc/nc_v29/parallel1_r56，
  10 例可移植语料，exit+stdout 比较；含 `_BitInt` R5 与 ELF R6 套件）。仍需扩到 ≥150 条独立语料并归档完整三向报告。
- C23 目标集：tri-tcc 第二列支持 `_BitInt(N≤64)`（精确宽度 + `_BinInt`
  运行库），N>64 明确拒绝；主路线 trirv_cc 仍在 parse 层拒绝 `_BitInt`
  （不在本项冒充主路线能力）。tri-tcc VLA 已支持（向上栈 alloc +
  `vla.topslot` 分槽恢复）；位域/`_Complex` 仍明确排除
  （`tinycc/C23-SUPPORT.md` §9）。
- 域 3：`setjmp`（16 层递归+canary+64 轮 fuzz）、`va_list`
  （int/long long/double/struct/指针 + 12 组随机布局 fuzz）、`malloc`
  （32×2000 + 1×100000 随机）、`qsort` 结构体回调、24 层嵌套 include
  已系统化入 `tests/trirv_guest_abi_subset.py`；每例双编译 SHA 一致并
  双执行。TF45 add/div/sqrt/cmp 已整数化，`trirv_float_arith_fuzz.py`
  3000 对随机 raw 0 mismatch。
- 域 4：TRVOBJ **v2** 为 TriRV 原生可重定位格式（段对齐字段；多对象
  链接/并行链）；新增 **ELF64 ET_REL** 对象 writer（完整 symtab/strtab +
  `.rela.text/.rela.rodata/.rela.data`）与本链接器 reader/linker 闭环，
  `tests/trirv_tcc_elfobj.py` 通过。e_machine=243 占位、custom reloc 在
  外部 GNU 工具显示 Unknown；外部 ELF loader/GNU ld 互操作仍是非阻塞
  外围项（`docs/TRIRV-ELF-ABI.md`）。
- 域 5：`TRV_AUDIT_CANONICAL` 已实现；`trirv_native` 函数体/原型/
  函数指针 4 项已实现（`tests/trirv_tcc_native.py`）；跨 TU native 符号
  矩阵与完整 >8 浮点参数矩阵仍待补。
- 域 6：`__LDBL_MANT_DIG__ < 53` 编译期硬拒绝；53/64-bit 宿主已改用
  IEEE-754 位拆解 + 32-bit limb bignum 精确 TF45 回退（不依赖 long
  double 宽度）。6 边界 + 134 随机 binary64 对 Python oracle 一致；
  seed `842d0707…`；Linux x86_64 实机跨宿主复跑仍待补。
- 域 7：Mini-Selfhost 已入册（冷 37.6s/热 0.05s，多 TU+浮点+va）；
  W/X 固定点已归档 manifest；全量固定点仍非每次门禁执行项。

在上述全部关闭前，版本状态保持 **WIP**，不得发布正式版本号。
