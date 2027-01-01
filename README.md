# TriRV —— 三进制 RISC-V 风格的指令集架构

> 名字来自 **Ternary + RISC-V**。它是一个 **ISA 规范**，当前以**软件虚拟机**的形式实现，
> 不是物理芯片，也不是编译器。最后核对：**2026-11-19 08:07**（数据均为本机实测）。

## 一、三层身份，不要混

| 层次 | 是什么 | 在哪 |
| --- | --- | --- |
| 规范 | TriRV ISA：45-trit 字、32 寄存器（x0–x31，与 RV32I 同名同号）、20-trit 定长指令、六种格式、27 syscall | `docs/isa/ternary-isa-design.md`、`docs/archive/abi/ternary-abi-minimal.md` |
| 实现 | 虚拟机（"硅片"就是解释器）：取指/译码/执行 | `trirv_vm.py`、`vm.c`、`isa.py` |
| 工具链 | C 编译器、汇编器、编码器、libc | `cc.c`、`asm.py`、`encoder.py`、`libc.c` |

编译器的"栈式 vs 寄存器式"是**工具链内部**的代码生成策略，不是 TriRV 的属性。
TriRV 从第一天就是 Load-Store 架构，没有"栈机器"模式。

**"实现"这一层跑在二进制宿主上，不污染"规范"那一层。** 指令执行的四个步骤：

```
取指  4 个 tryte（每个 0..242）→ 合成 20 trit 指令字
译码  按 t19..t0 切字段
执行  寄存器值是 __uint128_t 容器里的 0..3^45-1，按 3 的幂做运算
写回  rd = 结果 mod 3^45
```

`__uint128_t` 是**载体的容器**，不是语义——宿主只有二进制整数类型，只好用它装
一个三进制数值；所有进出容器的运算都按 3 的幂定义（`divmod243`、`p *= 243`、
`mod 3^45`）。换成三值电路，这套语义一个字都不用改。逐条审计见规范 §1.2，
**结论：语义层已无二进制依赖**（历史上唯一一处 `AND/OR/XOR` 直调宿主 `& | ^`
已于 2026-11-19 改为逐 trit）。

> 测成本必须用 **C VM**（Python VM 的 ~76 ns/条 是解释器开销）。
> C VM 的**绝对墙钟**不代表硬件周期（宿主 `ADD` 一条 128 位指令，硬件是 9 个 tryte
> 的串行进位），但**相对成本与 tryte 模型同量级**（`DIV/MUL`：VM 2.7×、模型 5.0×）。
> 模型独有的价值是"成本随宽度变化"，VM 的二进制运算宽度无关。见规范 §1.3。

## 二、定位与技术路线（重要）

**战略：以开源 RISC-V 为规范和标准，只替换"进制"这一层，不另建生态。**

二进制 → 三进制是**底层表示的变更**，不是重新设计一套 ISA。语义、ABI、工具链约定
应当尽量贴着 RISC-V 走，生态才有接续的可能。第一步必然是**虚拟机（软核）**先跑通，
硬件化在后。

| 阶段 | 内容 | 状态 |
| --- | --- | --- |
| 1 | 虚拟机软核 `trirv_vm`：取指 / 译码 / 执行 + 27 syscall | ✅ 已跑通 |
| 2 | **栈式 masm 先行**：手写汇编 / 宏汇编把程序跑起来 | ✅ 可用 |
| 3 | 自研 C 后端 `cc.c`：过渡实现与验证 | ✅ 覆盖 88% |
| 4 | **LLVM 寄存器式后端**：正式优化路径 | ⬜ 未开始 |

阶段 3 是自研的过渡手段（已验证寄存器式能带来 6× 级提升），最终寄存器式优化交给 LLVM，
不长期维护自研后端。

### 与 RISC-V 的差距：先分清哪本是定义账，哪本是成本账

**口径（2026-11-19 修正）**

三进制与二进制的规格差异是**预期内的**，也是**不可比的**。混在一起谈会得出错误结论：

| 账本 | 内容 | 怎么判 |
| --- | --- | --- |
| **定义层** | 基数、字长、值域、地址单位 | **不比优劣**。宽度是定义出来的，想要多大就多大；拿"能装多大的数"分高下没有意义 |
| **语义层** | RV32I 指令语义、ABI、C 语义 | **必须一致**，靠差分测试判 |
| **实现层** | 静态指令数、动态步数、墙钟、单步成本 | **必须实测**，只认可复现数字 |

代价只出现在第三本账上，且只有一种形态：把**外来的二进制语义**（wasm 的 mod 2^32、
8-bit 编址）搬到三进制机器上时，那条语义必须靠**额外指令**去模拟。反方向同理——
把三进制语义搬到二进制机器上要付 base-243 打包税（实测逐 trit 60.8ns vs 128 位打包 1.62ns）。
**两笔税都按指令计，不按位计。**

**A. 定义层差异（预期内，不作优劣比较）**

| 项 | RISC-V RV32I | TriRV |
| --- | --- | --- |
| 指令字 | 32 bit 定长 | 20 trit 定长（3²⁰≈2³¹·⁷） |
| 数据字 | 32 bit | 45 trit = 9 tryte |
| opcode | 7 bit 定值（LUI=0x37） | 3 trit（LUI=7） |
| 移位 | ×2 / ÷2 | ×3 / ÷3（三进制下移一位就是乘除 3） |
| 立即数 | 12 / 20 bit | 7 / 13 trit |

**B. 已解决的偏离**

| 项 | RISC-V | TriRV | 状态 |
| --- | --- | --- | --- |
| 寄存器数 | 32 个（5-bit 字段） | **32 个**（4-trit 字段，吃掉原空闲的 t6/t12/t16） | ✅ 2026-11-19 已对齐 |
| 别名编号 | x0–x31 | **x0–x31 完全一致**（t3-t6=28..31、s2-s11=18..27） | ✅ 已对齐 |
| LB/LH | 符号扩展 | **符号扩展**（5 trit −121..121、10 trit −29524..29524） | ✅ 2026-11-19 已对齐 |
| LBU/LHU | 零扩展 | **零扩展** | ✅ 一致 |

**C. 不是偏离的地方（容易误判）**

`char` 在 TriRV 里是**无符号**的 0..242。这看起来像偏离 RISC-V，其实完全一致——
RISC-V psABI 规定 plain `char` 默认无符号（GCC riscv 后端 `DEFAULT_SIGNED_CHAR = 0`），
TriRV 的 tryte 值域与它天然吻合。编译器据此对 `char`/`unsigned char` 发 `LBU`，
只有显式 `signed char` 才发 `LB`。

**D. 唯一的语义偏离：位运算**

RISC-V 的 `AND/OR/XOR` 是**二进制**按位；三进制寄存器里没有二进制位，
所以 TriRV 把它们定义为**逐 trit 三值逻辑**（2026-11-19 决议 B）：

| 指令 | 语义 | 同义 |
| --- | --- | --- |
| `AND`/`ANDI` | 逐 trit $\min$ | ≡ `TAND`/`TMIN` |
| `OR`/`ORI` | 逐 trit $\max$ | ≡ `TOR`/`TMAX` |
| `XOR`/`XORI` | 逐 trit $(a+b)\bmod 3$ | 三进制的"不进位加法" |

实测：`AND 12,10 = 9`、`OR = 13`、`XOR = 22`（二进制会是 8/14/6）。
这不是偷懒——二进制按位在三进制硬件上要么拆位（wasm 端实测 372–436 条指令/次），
要么根本不存在。连带后果：**C 的 `& | ^` 需要二进制语义，编译器现在明确报错**
（`UNSUPPORTED: 二进制位运算 &`），而不是静默算成三值 min。详见
`docs/isa/ternary-isa-design.md` §5.1。

**至此，TriRV 与 RV32I 在编码格式、寄存器命名、ABI、指令语义四个层面全部对齐，
剩下的差异只有三进制物理决定的位宽与进制换算，以及上面这一条位运算语义——
都属于定义层，不作优劣比较。**

指令语义覆盖率：**RV32I 40 条全部有对应**。

扩展现状：TM 乘除 8/8 ✅、Zicsr 6/6 ✅、TA 原子 9/11（缺 AMOMINU/AMOMAXU）、
特权仅 M 态（缺 SRET/URET、S 态、SFENCE.VMA）、无 FENCE.I、TC 压缩未实现、无 F/D/V。

## 三、目录导航

| 文档 | 内容 |
| --- | --- |
| `docs/isa/trirv-isa-spec-v1.0.md` | 当前 ISA 规范核对版（与 `isa/isa.py` 对齐；`trirv-isa-contract-review.md` 为契约审查） |
| `docs/trirv-privileged-spec-v1.0.md` | 特权架构规范 v1.0（完整架构范围 + 逐条实现状态；v1.0 实现 M/U-only） |
| `docs/isa/ternary-isa-design.md` | ISA 设计记录：格式、opcode、编码、§9 五项设计决策 D1–D5 |
| `docs/archive/abi/ternary-abi-minimal.md` | 早期 ABI 设计（已归档；现行采用 `docs/isa/trirv-unified-memory-abi.md`） |
| `docs/isa/trirv-unified-memory-abi.md` | 统一内存模型、栈帧、编译器 C 子集能力矩阵 |
| `trirv-firmware-architecture.md` | 跑在 TriRV 上的实时固件（RMS 调度、零运行期分配） |
| `PERF_REPORT.md` | 性能：编译期 Python→C 后端、运行期按 VM 代价定向 |
| `CC_寄存器式编译器说明.md` | 编译器内部：可写性约定、目标驱动赋值、寄存器池 |
| `WASM_ROUTE_A.md` | Wasm 栈式字节码 → TriRV 翻译器：内存模型取舍、指令映射、实测与限制 |
| `docs/isa/TERNARY_FLOAT_PROPOSAL.md` | 浮点扩展 TF 立项：格式、穿透 FPU 模型、F 指令草案、分阶段计划、待拍板 D-F1..D-F4 |
| `TINYCC_PORT_PLAN.md` | 工具链正式路线：TinyCC 移植（fork riscv64 后端→tri-gen），D-T1..D-T5 决策、T-0..T-3 原子分解、完成定义 |
| `LLVM_BACKEND_PLAN.md` | （已搁置）LLVM 后端计划——保留作决策历史，LLVM 降级为未来可选 |

## 四、快速开始

```bash
./build.sh                                  # 构建 trirv_cc + trirv_vm（PGO 三阶段）

./trirv_cc foo.c foo.trv foo.asm            # C -> TRV 二进制（第 3 参数可选，输出汇编清单）
python3 export_trv.py foo.c foo.trv         # 同上，但经 trirv_cc_backend（默认仍调 C 后端）
TRV_CC=py python3 export_trv.py foo.c foo.trv   # 强制 Python 参考后端做对照

./trirv_vm foo.trv                          # 执行
./trirv_vm -n 40 -t 1 foo.trv               # 多实例多线程压测
./trirv_vm -o 1000 foo.trv                  # dump 地址 1000 起的 9 tryte

### 容器格式与双引擎（ADR-17，2026-11-24 起）

- **trirv_cc 默认输出 TRV2 流制容器**（TC 压缩指令 3 tryte；musl 语料码长 -6.3%）；
  `TRV_FORMAT=1` 显式回退 TRV1 槽制（4 tryte/指令，永久可读，不再加功能）。
- **两个 VM 都按容器魔数自动选引擎**（TRV2=流制 PC 按 tryte 偏移；TRV1=槽制），
  文件名后缀不参与判别——`.trv` 名字装 TRV2 内容同样正确加载。
- 性能：fib(24) 分支密集口径 TRV2/TRV1 = 1.105×（pc→si 直接映射缓存后，
  修复前 2.34×），`python3 tests/run_perf.py` 可复测（ADR-31 口径）。
- tri-tcc 继续产出 TRV1；cc_backend（Python 参考栈）钉 TRV1（槽序词契约）。

python3 wasm.py foo.wasm foo.trv foo.s   # Wasm 字节码 -> TRV（第 3 参数可选，输出汇编）
python3 wasm_e2e.py                      # 112 例三路差分（含 P3 浮点 19 例；参考解释器 / PyVM / C VM）
python3 float_libc_e2e.py                # P4 浮点 libc 五函数契约（Fraction oracle × 双 VM）
python3 bench_wasm.py                          # Wasm 直译 vs C 寄存器式 的代价对比
python3 bench_bitops.py                        # 位运算在三进制上的真实成本（拆位数/op）
python3 bench_div.py                           # DIV 快路径 vs 72轮恢复除法 实测(ns/op)
python3 bench_float.py                         # TF 浮点精度/动态范围/全阶码 + P5 穿透成本（VM 级 F 指令 ns、编解码占比、尾数承载精度）
python3 -c "import base12 as b; print(b.to12(20), b.from12('18'), b.frac_to12(1,3), b.labelled(20), b.parse_labelled('18₁₂'))"  # 十二进制记数 + 进制下标标注：18 20 0.4 18₁₂ 20
python3 tritlogic_e2e.py                 # AND/OR/XOR 逐 trit 语义锁定（两套 VM 差分）
python3 tritref_test.py                  # tryte 数组参考实现：46164 项差分 + trit 级成本表
python3 tdd_contract.py                  # 契约测试（TDD，83 项：字段/执行/立即数/STRICT/代数律/struct ABI/移位）
python3 run_all_tests.py                       # 全量：一条命令跑完 65 套（59 快 + 6 慢），输出汇总表
python3 run_all_tests.py --fast                # 只跑快套件（59 套）
```

实测一条完整链路（2026-11-19 验证）：

```
$ printf 'int main(){int s=0;int i=1;while(i<=100){s=s+i;i=i+1;}return s;}\n' > /tmp/t.c
$ ./trirv_cc /tmp/t.c /tmp/t.trv /tmp/t.asm
  [cc.c] compiled /tmp/t.c: 12 instructions, 0 strings -> /tmp/t.trv
$ ./trirv_vm /tmp/t.trv
  [TriRV C VM] 指令=12 步数=609 exit=186 halted=1
```

## 五、当前状态（2026-11-24 全量复测：`run_all_tests.py` **65 套全 PASS**（59 快 + 6 慢）；TRV2 已切默认；虚拟磁盘透传已落地；musl stdio 探针 28/30；0 失败）

| 套件 | 结果 |
| --- | --- |
| `run_all_tests.py`（全量入口，三票否决：退出码 / `[FAIL]` / Traceback；STRICT 默认开启） | **43/43 PASS** |
| `test_isa_completeness.py`（编解码往返 + 语义 + D1–D5 守卫） | **86/86** |
| `tdd_contract.py`（契约测试：寄存器字段 / 立即数越界 / STRICT / 代数律 / struct ABI / 嵌套调用 / 移位） | **83/83** |
| `crt_e2e.py`（**crt0 + musl 启动链**：全局变量 / argc-argv / `__libc_start_main` / 函数指针 / 双 VM 零页 ABI 差分） | **29/29** |
| `musl_e2e.py`（**musl 风格 libc 层 + mini-busybox**：typedef/const/do-while/三目/复合赋值/cast、string+stdlib API、8 个 applet、stdin 文件/管道/argv 三通道） | **48/48** |
| `link_e2e.py`（**多文件链接**：`-l` 拼接、跨文件调用、重复定义检测、busybox 分层、跨单元全局独立、同名全局合并、弱全局（GLOBW）、导入函数作值、extern 声明、**fn-ptr 全形态**（全局/局部声明、变量调用）） | **22/22** |
| `octet_e2e.py`（**8-bit 视图层**：read8/write8 边界编解码，octet↔双 tryte，全 256 值无损往返，musl 的 CHAR_BIT 依赖在此满足） | **13/13** |
| `trvo_e2e.py`（**TRVO 目标文件**：导出/导入、UNDEF 检测、标签改写、全量去重 61 单元增量链接、跨单元字符串符号化、**闭包转发导出 + 弱符号**（#pragma weak 别名，强覆盖/纯弱双形态，PyVM+CVM 双跑）） | **25/25** |
| `musl_real_e2e.py`（**真 musl 源码编译试点**：musl 1.2.5 官方源码 string/stdlib 6 文件原样编译（仅预处理），15 项行为断言 + strstr 集成场景，双 VM） | **11/11** |
| `musl_wide_e2e.py`（**musl string/ 全目录覆盖**：46 文件批量管线——40 编译成功 / 6 语义不适用 SKIP（字节位图打包依赖二进制位运算）/ 0 失败；strsep/strlcpy/memmove/strcasecmp/memccpy 功能断言） | **7/7** |
| `switch_e2e.py`（**switch 契约**：匹配+break / fall-through / default / 无匹配 / 负 case 值 / 嵌套 switch / 乱序声明 / CVM 一致） | **9/9** |
| `compound_e2e.py`（**复合字面量契约**：return/初始化/实参三语境、负值截断、嵌套表达式成员、CVM 一致） | **6/6** |
| `qsort_rewrite_e2e.py`（**qsort 三进制重写契约**：乱序/已序/逆序/重复/单元素/负数/大数组/char 数组，双 VM） | **4/4**（2026-11-22 转正：函数地址符号化修复 fn-ptr 陈旧烘焙；期望值同步修正） |
| `strtol_rewrite_e2e.py`（**strtol 三进制重写契约**：各 base/0x 自动判定/正负号/溢出钳制/end 写回/坏输入，双 VM） | **4/4** |
| `difftest.py`（Python VM vs C VM） | 11/11 |
| `mdiff.py`（M 扩展差分，含 3⁴⁵ 边界） | 700/700 |
| `csr_diff.py`（CSR/trap 差分） | 4/4 |
| `charsign_e2e.py`（char 符号性 / LB-LBU 语义） | 21/21（含 C VM 交叉 21/21） |
| `tritlogic_e2e.py`（AND/OR/XOR 逐 trit 语义锁定） | 42/42（期望值 × PyVM × C VM） |
| `bitview_e2e.py`（C 的 `& | ^ ~` 与 `<< >>`，三值本征直发） | **245/245**（PyVM + C VM 双跑） |
| `cc_py_bitop_e2e.py`（Python 后端位运算/移位契约，三值本征） | **15/15**（含 `~0=-1`、XOR 不自反、×3^k 移位） |
| `float_e2e.py`（TF 浮点 P1：base-3 ↔ (mant,exp3) 分离穿透，双档 TF20/TF45） | **144/144**（含 ±0/±Inf/NaN、3^e、舍入 1 ULP、极端 exp3=29523 分离往返） |
| `float_isa_e2e.py`（F 扩展指令 P2/P3：FADD/FSUB/FMUL/FDIV/FSQRT/FLW/FSW/FEQ/FLT/FLE + .S 双档） | **39/39**（编码往返 + PyVM 语义 + PyVM×C VM 字节差分；`tf_ratio` 整数正确舍入彻底消除跨 VM 1 ulp 漂移） |
| `base12_e2e.py`（十二进制表示层：to12/from12/frac_to12 + 数码定义 + 进制下标） | **72/72**（基数自指：'12'在十二进制=14、本进制写作'10'；18₁₂/20₁₀ 标注往返；round-trip 0 错） |
| `tritref_test.py`（tryte 数组参考实现，无二进制容器） | 46164/46164（差分）+ 3 个端到端程序 |
| `*_e2e.py`（C 编译到执行全链路） | **16/16 套**（`TRV_CC_STRICT=1` 下同样 16/16） |
| `wasm_e2e.py`（Wasm 三路差分：参考解释器 / PyVM / C VM） | **112/112**（含 P3 浮点 19 例：双档四则/sqrt/比较/局部变量/双档共存） |
| `fuzz.py` / `_mem` / `_csr` | 1500 / 1000 / 800 case，字节级 MATCH |

性能（对比 Python 栈式后端，32 寄存器 + LB/LH 对齐后复测）：

```
源程序            Python 编译   C 编译    加速    指令(Py)  指令(C)   收缩
小(2 行)           125.6ms   2.4ms   52.0x      133      22    6.05x
中(41 函数)        125.0ms   3.0ms   41.4x     4768     631    7.56x
大(201 函数)       128.1ms   5.5ms   23.1x    23328    2476    9.42x

热循环 20 万次 s=s+i*3-i/2：2020 万步 0.2368s → 240 万步 0.0380s（6.23×）
```

## 六、已知缺口

0. **musl 是"风格对齐的 libc 层"而非 musl 源码**（2026-11-19 步骤 7 落地）：
   启动链（`crt.c`）+ libc API 层（`musl.c`：string/stdlib/errno）
   + mini-busybox（`busybox.c`：echo/cat/wc/head/dirname/basename/true/false，
   按 argv[1] 分派 applet，退出码 Unix 惯例 0/1/127）已全部打通并有 e2e 锁定。
   **链接器已到位（mini 形态）**：`trirv_cc 主文件 -l 库文件...` 按序拼接成
   单一翻译单元，支持跨文件调用、先原型后定义、重复定义检测（link error），
   busybox 已改为正式分层构建 `-l musl -l crt`（`link_e2e.py` 14 项锁定）。
   **CHAR_BIT 冲突已解（视图层方案，2026-11-19）**：`read8`/`write8`（syscall
   5000/5001，TriRV 扩展区）在 syscall 边界做 octet↔双 tryte 编解码
   （o → [lo=o%243, hi=o/243]），内存保持纯三进制，全 256 个 octet 无损往返，
   双 VM 一致。musl 的 `read/write` 内部换用这对原语即可满足 CHAR_BIT==8。
   **TRVO 目标文件已到位（2026-11-19）**：`trirv_cc src.c out.trvo` 导出文本
   行式中间格式（FUNC/PARAM/LINE/GLOB/STR），`-l xxx.trvo` 导入链接——
   musl+crt 可**预编译一次、多次链接**（增量构建）；可执行 .trv 链接期做
   undefined reference 检测（目标文件豁免）；跨单元 `_L*` 标签自动改写
   `_X<单元>_<n>` 防冲突；重复定义检测对 TRVO 导入同样生效。
   与真 musl 的剩余差距：musl 的 arch 层（内联汇编——改写为 read8/write8
   形态 + TRVO 分发）、弱符号语义。
   **musl 覆盖总账（2026-11-20 P4 后）**：src/string + src/stdlib 共 66 文件
   （非宽字符），批量管线 = 65 编译 OK / 1 SKIP（explicit_bzero 内联汇编屏障）/ 0 FAIL。
   浮点系 5 文件（strtod/atof/ecvt/fcvt/gcvt）自 P4 起经 musl 三进制原生重写
   （TF45 raw ABI，Fraction 精确 oracle 契约锁定），"TriRV 无浮点" SKIP 理由撤销。
   **musl/ = 三进制原生改编层**：上游依赖二进制位运算语义的文件
   在此重写（纯三进制原则：语义适配硬件，不跳过），每文件注释逐条
   标注与上游差异。已重写：memset/memcpy/strcspn/strspn/strstr/memmem/
   div/ldiv/lldiv/imaxdiv/qsort/strtol/strsignal（13 文件，均有行为
   断言锁定）。
   **决策记录：浮点系 → ISA 演进立项（2026-11-20）→ P4 libc 浮点系落地（2026-11-20）**
   （strtod/atof/ecvt/fcvt/gcvt）。原为"永久 SKIP：TriRV 无浮点"，因 wasm 必然涉及 f32/f64
   且用户定调"三进制浮点格式属 ISA 演进"，已立专项：**尾数[1,3)穿透宿主 FPU + 指数走整数
   ALU，ISA 格式与语义保持三进制**。P1–P3+P5 已完成（F 扩展 74+ 指令、wasm 浮点对接
   112 例、穿透成本实测），P4 落地 musl/strtod.c + ecvt.c：TF45 raw ABI、
   6 字走位 + 精确终除、Fraction oracle 契约（`float_libc_e2e.py`）、批量管线
   65/66 编译。关键更正（2026-11-20）：binary64 的"64 位"是 IEEE 软件规范而非物理事实，
   不拿 double 值域当格式天花板——全阶码可表示，无"穿透缺口"。立项书见
   `docs/isa/TERNARY_FLOAT_PROPOSAL.md`（D-F1..D-F4 已拍板，P1 编解码已落地 144 项契约）。
1. ~~**C 后端覆盖 130/148 = 88%**：struct 按值传参 / sret 返回未实现~~ ——
   **2026-11-19 已补齐**，C 后端 148/148。约定与 Python 后端一致：调用方传结构体
   源地址、被调方入口逐字拷进本地副本（修改完全隔离）；sret 由调用方在帧内预留缓冲、
   `a0` 传地址、`return` 逐字拷入。每个 sret 调用点各占一块独立缓冲，`f(g(),h())`
   不会互相覆盖。验证：`byvalue` 17/17、`stackargs` 11/11，**两者都在
   `TRV_CC_STRICT=1` 下通过**（此前是 9/11 与整套失败）。
   > **2026-12-04 起默认 strict**：`trirv_cc_backend` 未设置 `TRV_CC_STRICT`
   > 时 C 后端失败直接报错；只有 `TRV_CC_STRICT=0`（或 `TRV_CC=py`）才走
   > Python 参考实现。strict 覆盖率快照见 `docs/archive/snapshots/P2-STRICT-COVERAGE.md`。
2. ~~**二进制位运算 / 移位只在 C 后端**~~ —— **2026-11-22 本征化**：C 方言拍板
   三值本征（不模拟 ISO C 二进制语义，方案 A 适配层退役）——`& | ^ ~ << >>` 在
   **C 后端（`cc.c`）与 Python 参考后端（`cc.py`）都直发**本征指令
   （TAND/TOR/XOR/TNOT + SLL 系，各 1 条、零工作寄存器），15 项契约锁定
   （`cc_py_bitop_e2e.py`），含 `~0 = -1`、XOR 不自反、×3^k 移位。
   两套后端语义一致，不再需要为位运算专门切 C。
3. ~~**VM 的 DIV 慢**~~ —— **2026-11-19 已优化，DIV 不再是热点**（`python3 bench_div.py`
   实测，含循环/调用开销，Apple M2）：
   - 默认快路径（宿主 128 位整数除法）：**3.7 ns/op**（纯指令 ~0.7ns）
   - `TRIRV_NO_HW_DIV`（72 轮逐位恢复，三值电路参考）：**117.7 ns/op**，慢 31.6×，
     仅给无 128 位除法的宿主用，不进默认路径
   - `>>` 的代价仍主要落在 DIVU 上（`a>>3` 19 步里 11 步是 DIVU），但 DIVU 本身已快。
   - **估商方案的探索结论（2026-11-20，避免重复踩坑）**：长浮点估商 + 有限修正
     在**全 2^128 域**最坏修正步数达 87890（截断误差无界，退化比恢复除法还慢）；
     逐 tryte 分块（5 bit/轮）虽正确但每轮减法循环平均 16 次、总步数反超 72 轮。
     两者都不满足"确定性、步数有界"的要求，故**不采用**。宿主 128 位除法快路径
     已是工程最优，乘法逆元估商不再有收益。
4. **动态指令少 8.4× 但墙钟只快 6.5×**：单步成本随指令类型差异极大（MUL ~70ns、
   DIV 已降到 ~3.7ns）。DIV 已优化，剩余差距主要来自 MUL 与访存，后续由编译器
   避开贵指令（如常量乘展开成加法链，已在用）。
5. **1-tryte 局部变量一律落栈**：`char`/`signed char`/`unsigned char` 不再走寄存器分配。
   原因是寄存器里没有"截断到 5 trit"的归一化点，`signed char c=200` 会原样返回 200 而不是 −43。
   落到栈上后，写用 `SB`（mod 243 截断）、读用 `LB`/`LBU`（按符号性扩展），语义与 C 一致。
   代价是每次读写多一次访存，但这些变量本来就在热循环里很少见。

## 七、Wasm 前端（路径 A，2026-11-19 落地）

三进制能不能跑栈式字节码？**能，已跑通。**

- `wasm.py`：Wasm 二进制 → TriRV 汇编。**操作数栈驻留寄存器**（t0–t6），
  leaf 函数的局部变量驻留 s1/s2，`local.get x … op … local.set x` 就地更新
- 三路差分 112/112：参考解释器 × Python VM × C VM，含 hello world 中文输出字节一致
- **浮点已支持（P3，2026-11-20）**：f32/f64 常量在**编译期穿透** IEEE 位模式 → TF raw，
  运行时只跑三进制 F 指令；四则/sqrt/比较/load/store/浮点局部变量/双档共存全通，
  19 个浮点用例三路字节一致。档位自主定义（TF20=1+5+14、TF45=1+10+34 trit），
  不照搬 IEEE 语义；详见 `docs/isa/TERNARY_FLOAT_PROPOSAL.md` §5.2/§5.3
- **穿透成本已实测（P5，2026-11-20）**：FADD 105ns（9.1×ADD），其中 ~88% 是 base-3
  编解码、FPU 本体 ~1ns——税在进制转换不在浮点运算；FLW/FSW≈LW/SW（边界零税）；
  方案 B/硬件直通/double-double 均裁决不需要，分离表示改造列为 VM 优化项；
  详见 `docs/isa/TERNARY_FLOAT_PROPOSAL.md` §5.5 与 `bench_float.py`
- 关键选择：**1 wasm byte = 1 tryte，地址零偏移**（寻址零换算指令）；
  值域差（243 vs 256）属定义层，不计成本，**成本只算"模拟 mod 2^32 / mod 2^8 的规整指令"**
- 实测（求和 1..100000）：动态步数 4,700,071 → **2,245,770（−52.2%）**
  - 对 C 寄存器式（int=45 trit）：4.49× 动态 / 2.99× 墙钟 —— **含语义税，非对等比较**
  - 对 C 寄存器式（手写 i32 归正）：**1.50× 动态 / 1.45× 墙钟** —— 公平对照
  - 单步成本 7.7 vs 8.0 ns，差距全在指令条数，VM 没变慢
- **位运算已支持**（and/or/xor/shl/shr/rot/clz/ctz/popcnt）：32 轮无除法拆位，
  代价 372–436 条/op —— 基数转换的物理成本，实测见 `bench_bitops.py`
- 不支持：i16/i64、br_table、call_indirect、浮点 min/max/abs/neg/round、浮点形参/转换
- 详见 `WASM_ROUTE_A.md`

## 八、最近话题（2026-11-19）

- **战略定调**：以开源 RISC-V 为规范和标准，只做进制层面的底层替换，不另建生态；
  软核（虚拟机）先行，栈式 masm 先跑通，LLVM 寄存器式后端后期接入。
- **D3 撤销，寄存器 27 → 32**：4-trit 字段吃掉原空闲的 t6/t12/t16，20 trit 恰好用满，
  立即数布局零改动；别名表恢复 RISC-V 标准编号（t3-t6=28..31、s2-s11=18..27）。
  改动落在 `isa.py`（字段/NREG/决策）、`asm.py`（别名表）、两套 VM、`cc.c`
  （regname、REGTAB、TPOOL、PP_POOL、内部编码器 encR/I/S/U）。
- **LB/LH 改回符号扩展，与 RISC-V 语义对齐**：原先 `LB`≡`LBU`、`LH`≡`LHU` 全零扩展，
  是为了配合"char = 0..242 无符号"的 ABI；但 RISC-V psABI 本身就规定 plain `char` 无符号，
  所以 char 保留无符号、指令语义回归 RISC-V，两者并不冲突。现在 `char`/`unsigned char` 走
  `LBU`，只有 `signed char` 走 `LB`（−121..121）。
- 澄清 TriRV 定位：ISA 规范 / 虚拟机 / 工具链三层，不是"编译器"。
- 逐条核对 RISC-V 符合性：40 条语义全覆盖；差距只剩物理必然 5 项，已对齐 5 项、待决策 0 项。
- 同步文档：§6 opcode 表补齐 13–18 实际分配；刷新过时计数。
- 修复 `csr_diff.py` D3 用例构造错误：`mtvec=8` 指向非法指令自身形成自陷循环、
  `mepc+1` 应为 `+4`。修后两版 VM 一致，CSR 差分 3/4 → 4/4。

## 提交门禁（hooks）与 CI

clone 后启用入库的 pre-commit 钩子（跑 `--fast` 回归，约 3.5 分钟）：

    git config core.hooksPath .githooks

CI（.github/workflows/ci.yml）：push 跑 `--fast`（双平台），手动触发跑全量 + ASan/UBSan + 随机种子 fuzz。增强门禁本地手动：`python3 tests/run_all_tests.py --san`。
