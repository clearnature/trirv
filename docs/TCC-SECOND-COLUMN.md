# L1′ 第二列：tri-tcc 构建 tricpp（语义可用）

> 2026-11-30（0.1.37 更新）。目标：`cpp/c/*.c` + guest 运行库 → tri-tcc → TRV，
> 在 VM 上跑全语料，作为 trirv_cc 主路线之外的第二编译器交叉验证列。
> 结论：**第二列语义可用**——46 正例与 Python 原型逐字节恒等、28 反例
> 类/码一致；ABI 尺寸与 trirv_cc 逐项对齐。0.1.30 的「编译可达、语义
> 阻塞」已由两项后端根修与 short 数据模型收口关闭；0.1.32 进一步关闭
> 通用 C 后端的 T1 struct/sret、T2 >8 参数/变参参数块、T3 45-trit 字面量。

## 0.1.32 增量：通用 C 后端三个 spike 面关闭

| 检查 | 0.1.32 结果 |
|---|---|
| T1 struct | 按值传参隔离、sret 返回、参数+返回、含 char 拷贝、f().x 链式全过 |
| T2 栈参数/变参 | 9/10/12 参数、sret+9、struct+9、变参 10、printf 9 参数全过；L2 46/28/0 不回归 |
| T3 45-trit 字面量 | 3^45−1、有符号上限回绕、除/模/比较、十六进制、全局/static 初始化全过；>3^45 拒绝 |
| 专用套件 | `tests/trirv_tcc_abi_e2e.py` **29/29**（含 T4 拒绝项） |
| 差分模糊 | `tests/trirv_tcc_abi_fuzz.py` 64 例（本地 100+100 例）**0 分歧** |
| tricpp 构建 | **234,119 B**（T1/T2/T3 后；0.1.31 为 223,035 B） |
| tri-tcc e2e | **376 PASS / 0 FAIL / 196 用例** |

## 0.1.33 增量：T4/T5/T6a

| 检查 | 0.1.33 结果 |
|---|---|
| T4 位域/_BitInt | 与 trirv_cc 子集对齐：parse 层明确拒绝（修复前位域静默错值、_BitInt 断言） |
| T5 语料扩容 | 新增 `test50`–`test59`；语料 **84（56 正 + 28 反）**；第二列 **56/28/0** |
| T5 差分 | cport e2e **56 PASS / 0 FAIL / 28 SKIP**；C++ 变异模糊 40 例 **0 分歧** |
| T6a hermetic H1 | tri-tcc 从源码构建 tricpp+全部运行库；两次构建逐字节一致（234,119 B）；无 trirv_cc 产物 |
| T6b guest tri-tcc 自举 | **blocked**：语言面硬阻塞（tcc 自身源 60 处 `unsigned __int128` + `tcc.h` 位域）先于 `errno.h`；属独立自编译工程（详见 §0.1.37 后审计） |
| 门禁 | 新增 `trirv_tcc_hermetic.py` / `trirv_tcc_cpp_fuzz.py` |

## 0.1.34 增量：RAII 同名对象 + struct 解引用根修

| 检查 | 0.1.34 结果 |
|---|---|
| 语料 | **85（57 正 + 28 反）**；新增 test60 兄弟作用域同名 RAII |
| 第二列 | **57 正例字节恒等 / 28 反例类码一致 / 0 FAIL** |
| cport e2e | 57 PASS / 0 FAIL / 28 SKIP |
| 根修 | `trirv_cc eval(N_DEREF)`：struct/数组解引用返回地址，修
  `struct S b=*p` 丢高偏移字段；`tests/trirv_cc_deref.py` 2/2 |
| 模糊 | C++ 变异模糊 40 例（含 test60）0 分歧 |

## 0.1.35 增量：块级 RAII 析构 + return 求值序

| 检查 | 0.1.35 结果 |
|---|---|
| 语料 | **86（58 正 + 28 反）**；新增 test61 块级 dtor |
| 第二列 | **58 正例字节恒等 / 28 反例类码一致 / 0 FAIL** |
| cport e2e | 58 PASS / 0 FAIL / 28 SKIP |
| 语义 | 作用域退出逆序 dtor；return 先求值入临时再析构；try/catch dtor |
| 顺带根修 | 值类形参成员访问 `h.p`、指针成员方法接收者、catch 内再抛
  `__ex_new`（rethrow 14→24） |
| oracle | 可比正例全部与 clang++ 一致（test37=13、test58=63、61=66） |

## 0.1.36 增量：guest 二进制读

| 检查 | 0.1.36 结果 |
|---|---|
| VM read8 | fd≥3 文件通道；C/PyVM 同构（部分读/EOF/错误码） |
| stdio | `fgetc` 二进制解 0..255；`fread8` 2-tryte/octet 扩展 |
| 第二列 | tri-tcc syscall shim 补 `read8`，同套件通过 |
| 套件 | `tests/trirv_cc_binread.py` 全过 |
| ABI 文档 | `docs/trirv-octet-read-abi.md` |

## 0.1.37 增量：四类过收转负 + oracle 校正

| 检查 | 0.1.37 结果 |
|---|---|
| 负向 TDD | const 方法 K2、先用后声明 E0、不完整类型 E0、无关 static_cast E0 |
| 语料 | **90（57 正 + 33 反）**；新增/转负 test21/62/63/64/65 |
| 第二列 | 57 正例字节恒等 / 33 反例类码一致 / 0 FAIL |
| cport reject | 90/90 类+码一致 |
| oracle | `tools/cpp_oracle_diff.py`：55 一致 / 0 clang 失败 / 1 目标模型 / 1 有意 / **0 REAL_DIFF** |
| 校正 | SIGABRT 归一 134；typeinfo/stddef include；stdout 比较 |

> **oracle 观测面边界（2026-11-30 量化）**：57 正例中 **0 个产生 stdout**，
> stdout 比较空转；实际只比每个用例一个 8-bit exit（去重 43 种观测向量，
> 1 例 exit 0）。仅 clang++ -O0/原 C++ 源，33 反例不进 oracle（其中 26 个
> clang 也拒绝、7 个 clang 接受=子集边界）。故「0 REAL_DIFF」= 最终 exit
> 无差异，不是语义等价。-O2 自洽 55/57（test48 除零 UB）；UBSan 仅
> test48；生成 C 交宿主 clang 34/57 可编译 / 31 一致 / 3 差异。量化工具
> `tools/oracle_coverage.py`；全面化方案见 §5。

## 0.1.37 后审计：T6b / T3 / 子集边界（2026-11-30）

方法同 0.1.36 oracle 审计：每条声称 → 最小探针 → 双编译器/原型实测 →
分类（真实缺口 / 有意拒绝 / 源可移植性 / 目标模型 / 误判）。

### T6b：不是「errno.h 首阻塞」，语言面才是硬阻塞

| 探针 | 结果 |
|---|---|
| `unsigned __int128 x;` 交 tri-tcc | `error: ';' expected (got 'x')` |
| tcc 自身源 `__int128` | **60 处 / 6 文件**；`tccpp.c`/`tri-gen.c`/`tcc.h` 在 `TCC_TARGET_TRIRV` 下无条件使用 |
| `struct { unsigned a:1; ... }` | `error: TriRV: bit-fields are not supported` |
| `tcc.h` 位域 | `SymAttr` 5+1+…、`FuncAttr` 3+2+1+…、`sym_attr.linker_sym:1` 等解析/语义核心结构 |
| `#include <errno.h>` | `include file 'errno.h' not found`（`port_tcc` 仅 9 头 + `sys/wait.h`） |
| 其余宿主头 | fcntl/setjmp/time/math/sys/mman/sys/stat/sys/time/sys/ucontext/dlfcn/glob/malloc/inttypes/assert… |

分类：**误判（口径不完整）**。`errno.h` 只是最浅一层；即使补齐全部头文件，
tri-tcc 仍无法解析自身源码的 `__int128` 与位域。T6b 应重排为：
① 语言面（`__int128` 常量/运算 + 位域，或把 tcc 源改写为不用它们）→
② guest libc/OS 面（头 + mmap/setjmp/dlfcn/stat/time）→
③ 静态 libc/链接器与 bootstrap 固定点。任一阶段都不是「补头文件」可完成。

### T3：双编译器实测，真实边界远低于 2^64

| 上下文 | 值 | tri-tcc | trirv_cc |
|---|---|---|---|
| case | 2^31 | exit 7 ✅ | **编译失败 IMM7 overflow** |
| case | 2^63 | exit 7 ✅ | 编译过，**永不匹配 exit 3** |
| case | 2^64−1 | exit 7 ✅ | 编译过，**永不匹配 exit 3** |
| case | 2^64 | 明确拒绝（45-trit 常量表达式） | 编译过，**永不匹配 exit 3** |
| case | 3^45−1 | 明确拒绝 | 编译失败 IMM7 overflow |
| enum | 2^31 / 2^63 / 2^64−1 | 0/0/255 ✅ | 0/0/255 ✅ |
| enum | 2^64 | 明确拒绝 | 0 ✅（值在 45 trit 内） |
| enum | 3^45−1 | 明确拒绝 | 82 ✅ |
| 数组长度 | 2^31 | 拒绝 invalid array size | **接受并运行** |
| 数组长度 | 2^63 | **接受并运行** | **接受并运行** |
| 数组长度 | 2^64−1 | 拒绝 | **接受并运行** |
| 数组长度 | 2^64 | **接受并运行** | 拒绝 zero-size array |
| 数组长度 | 3^45−1 | **接受并运行** | **接受但 exit 135（异常）** |

分类：**原声称部分误判，且掩盖了更严重的真实缺口**。

- 「case/enum >2^64 明确拒绝」只对 tri-tcc 的 case/enum 成立；原因是
  CValue 64-bit 槽 + `expr_const64` 对 BIGLIT 拒绝，不是「需要 45-trit
  case 表」一句话。trirv_cc 的 enum 实际支持到 3^45−1。
- trirv_cc 的 case 在 **2^31 就编译失败**，2^63..2^64 静默不匹配——
  这是主路线静默错码，优先级高于 45-trit case 表（**0.1.38 已根修**）。
- 数组长度两列都没有稳定拒绝：tri-tcc 在 2^63/2^64/3^45−1 接受，
  trirv_cc 在 2^31/2^63/2^64−1 接受，存在尺寸截断/栈帧溢出风险。
  「数组长度 >2^64 明确拒绝」不成立。

### 其他子集边界：14/14 诚实拒绝，无静默过收

| 探针 | 结果 |
|---|---|
| 函数模板全特化 | ParseError（期望 `::`，得 `(`） |
| 类模板偏特化 | ParseError（期望 `{`，得 `<`） |
| 非类型模板参数 | ParseError（期望 `typename`，得 `int`） |
| 变参模板 | ParseError（期望 ID，得 `...`） |
| constexpr / lambda / decltype | ParseError |
| auto 局部变量 | SemaError E0（类 auto 未定义） |
| 模板递归 / 显式实例化 | ParseError |
| switch / enum / 数组（C++ 前端） | ParseError（T3 不适用） |

分类：**声称准确**（均为明确拒绝，无静默接受）；唯一改进项是诊断
措辞仍偏通用（如 auto 被当类名），不影响语义诚实性。

## 0.1.38 增量：trirv_cc case 45-trit 常量分发（主路线根修）

审计发现的 trirv_cc case 静默错码已根修：

| 检查 | 0.1.38 结果 |
|---|---|
| 根因 | 解析只存 `num`（long long）；分发 `ADDI ..., (int)num`。2^31 截成负数 → IMM7 overflow；2^63..2^64 截成 0/-1 → 永不匹配 |
| 修复 | `N_CASE` 增存 `numw`（45-trit 全精度）；分发改 `load_imm128(t2, numw)` + SUB/BEQ，禁止 int 窄化 |
| TDD | `tests/trirv_cc_case_const.py`：2^31/2^63/2^64−1/2^64/3^45−1、-1、多 case、no-match、enum 回归、非字面量拒绝 **11/11**（修复前 2/9；新增 2 个拒绝项） |
| 双列差异 | `tests/trirv_tcc_case_biglit.py` **5/5**：tri-tcc ≤2^64−1 接受、>2^64 拒绝；trirv_cc 到 3^45−1 均正确 |
| 旧期望更正 | `trirv_tcc_abi_e2e.py` 移除「两列都必须拒绝 3^45−1 case」过时项（29→28 用例）；能力差异移交新套件 |
| 回归 | L1/L2/L3、第二列 57/33、H1、fuzz 40 全过；全量门禁 **113/113（753.3s）** |

## 0.1.39 增量：数组尺寸 45-trit 解析 + 对象上限（主路线根修）

审计发现的数组长度静默截断已根修：

| 检查 | 0.1.39 结果 |
|---|---|
| 根因 | `dim_text` 取 `t->num`（long long）写维度串；`array_count` 用 `atoi`；`ty_bytes` 用 int 乘法。2^31/2^63 截断/溢出 → 编译过但极小帧；2^64 → 0 → "zero-size"；3^45−1 → 运行期才 exit 135；`char a[N]` 静默 0 尺寸 |
| 修复 | 维度只接受正整数字面量（45-trit `numw`）；单对象上限 **3^14=4,782,969 trytes**（16MiB 栈约 29%，留多对象余量）；`ty_bytes` 改 tri_wide 逐维乘积检查，禁止 int 截断/溢出；负值/非字面量/超限编译期明确拒绝 |
| TDD | `tests/trirv_cc_array_size.py` **17/17**：1024/1M/3^14 接受；3^14+1、2^31、2^63、2^64、3^45−1、负值、const 维度、多维乘积溢出拒绝；二维/全局 1024 正常；全局 300k 因 256K 数据区拒绝；typedef 数组（合法/超限/非字面量）同口径 |
| 顺带根修 | `typedef int arr3[3]` 原先直取 `dim->s`（TK_NUM 的 s=NULL）生成 `int[(null)]`，静默 0 尺寸；改走 `array_dim_text`。`trirv_cc_e2e.py` 70/70（print tee 的重复 `file=` 也修） |
| 回归 | L1/L2/L3、第二列 57/33、cpp e2e 161、case 11/11、双列 5/5、e2e 70/70 全过；全量门禁 **114/114（715.3s）** |

## 0.1.40 增量：L0–L7 oracle 全面化 + 生成 C 合法性根修

新增 `tools/cpp_oracle_strict.py` / `tests/trirv_oracle_strict.py`（L1–L5）、
`tests/trirv_cpp_semantics_fuzz.py`（L6）、`tests/trirv_cpp_cross_backend.py`（L7）。

| 层 | 0.1.40 实测 |
|---|---|
| L0 产物恒等 | 既有 `trirv_selfhost_l2*.py`：57 正例字节恒等 / 33 反例一致 |
| L1 exit/stdout | 55 same / 1 target(test31) / 1 UB(test48) / 0 diff；stdout 仍 0/57 非空 |
| L2 4×滚动校验和 | 51 same / 1 UB / 5 skip（非 int/类返回值）/ 0 diff |
| L3 生成 C 交宿主 clang | 53 same / 2 宿主模型 / 1 target fail / 1 UB / 0 review |
| L4 负例 | 26 clang 同拒 / 7 子集白名单 / 0 review |
| L5 -O0/-O2/-Os + UBSan | 55 自洽 / 1 UB(test48) / 0 opt-diff / 0 额外 UBSan |
| L6 语义变异模糊 | 门禁 64 例 0 REAL_DIFF；本地 300 例 0 REAL_DIFF |
| L7 跨后端运行时 | trirv_cc vs tri-tcc **57/57 一致** / 0 diff / 0 编译失败 |

L7 顺带根修（生成 C 合法性/语义）：

1. 类按值实参不再发 `&q`，改按值传（test57/59 对 tri-tcc 原为非法 C）。
2. ctor 前向声明（test17/18/22 的「redefinition/隐式声明」）。
3. 稳定分配 ABI `__tri_new/__tri_delete`，避免与 tri-tcc 内建
   `malloc(size_t)` 冲突（test30）。
4. 函数末尾/ catch 末尾为 return 时不再发射死 dtor/清理
   （tri-tcc 对 return 后死代码的 CODE_OFF 抑制不完整；test45/47e/58）。
5. e2e libc trvo 增加源码 mtime 检查，拒绝旧产物。

已知 tri-tcc 后端 bug：`int f(){ return 5; side(); }` 曾 exit 2（应 5）——
0.1.41 已根修：`tri_add_patch*` 缺上游 `greloca` 的 nocode 守卫，
死代码补丁落到 return 跳转槽。见 §0.1.41 与
`docs/TCC-RADIX-AUDIT.md`。

验收：全量门禁 **117/117（1105.3s）**；strict oracle 0 未分类差异；
L6 64 例 0 REAL_DIFF；L7 57/57 一致。

## 0.1.41 增量：tri-tcc 死代码补丁记账根修 + 进制中立性审计

| 检查 | 0.1.41 结果 |
|---|---|
| 根因 | 上游 `greloca()` 有 `if (nocode_wanted && s == cur_text_section) return;`；tri-gen 自建 `tri_add_patch*` 绕过它，且用 `ind-4/ind-8` 登记被 `o()` 抑制的指令槽。`return 5; side();` 的 side 补丁落到 return 跳转槽，链接器把 return 改写成 call side |
| 证据 | 同一 TCC 源码的宿主 arm64 tcc 对 `f()` 只发 `mov w0,#5`，无 side 调用/重定位；tri-tcc 修复前 exit 2，修复后 5 |
| 修复 | `tri_add_patch()` / `tri_add_patch_idx()` 增加 `if (nocode_wanted) return;`（4 行，对齐上游不变量） |
| TDD | `tests/trirv_tcc_deadcode.py` **5/5**：死调用/死全局写/死取址/goto 跨死代码/活调用 |
| 回归 | ABI 28/28；ABI fuzz 64 例 0；第二列 57/33；H1 242,694 B 双构建一致；C++ fuzz 40 例 0 |
| 架构 | 新增 `docs/TCC-RADIX-AUDIT.md`：分类=适配层不变量丢失，非 TCC 原始架构/非三进制本身；给出 `TargetInfo` 中立化路线 |
| 验收 | 全量门禁 **118/118（1072.6s）** |

## 0.1.42 增量：类值形参语义守卫（拒绝静默 C 复制）

| 检查 | 0.1.42 结果 |
|---|---|
| 问题 | `struct T p` 按值复制不调用用户 copy ctor、无参数 dtor（探针 5 vs clang 50） |
| 守卫 | Python/C sema `check_args` + 显式构造/`new` 路径：类值形参的类型含用户拷贝构造或析构 → `E0` 明确拒绝 |
| TDD | `tests/trirv_cpp_byvalue_guard.py` **5/5**：普通类按值 exit 7；用户 copy ctor / dtor 按值 Python+C 端口双拒绝；`T b=a` copy-init 仍 exit 50；`W w(a)` CtorStmt 路径同样拒绝 |
| 回归 | cpp e2e 161/161；cport e2e 57/0/33；L2 57/33/0；cport reject 90/90 |
| 定位 | 这是**前端语义缺口**，不是 tri-tcc 后端；exact support 需 pointer-arg + 局部 copy ctor + 参数 dtor |
| 验收 | 全量门禁 **119/119（1107.4s）**；0.1.43 CtorStmt 路径补洞后 **119/119（1112.9s）** |

## 0.1.44 增量：tri-tcc 向上栈 ABI + 数组界/全局数据上限

| 检查 | 0.1.44 结果 |
|---|---|
| 根因 | tri-gen 照搬 RISC-V 向下栈（`sp -= d`），与 TriRV ABI「262144 起向上」相反；1M 局部数组下溢到 3^45 附近 exit 135 |
| 栈修复 | 保存槽 [S,S+18)、s0=S+d+18、局部负偏移在帧内；epilog `sp=s0-(d+18)`；调用参数块 [S,S+block)、sp+=block、t6=S；有符号 sp 相对偏移 |
| 数组界 | 维度正整数字面量且 ≤3^14；`type_size` 逐维乘积检查；2^31/2^63/2^64/3^45−1/负值/多维溢出明确拒绝 |
| 全局数据 | link 层数据顶 ≤262144（栈基址），300K 全局明确拒绝，不再与 main 帧保存槽静默重叠 |
| TDD | `trirv_tcc_array_size.py` **12/12**：1024/1M/3^14 运行；超界/2^31/2^63/2^64/3^45−1/负值/多维乘积/全局 300k 拒绝 |
| 回归 | ABI 28/28；ABI fuzz 64/0；第二列 57/33；H1 243,561 B 双构建一致；L7 57/57；deadcode 5/5 |
| 架构 | `docs/TCC-RADIX-AUDIT.md` §6：栈方向是兼容/适配问题；`stack_grows_up`/`stack_base` 应入 TargetInfo |
| 门禁 | `--jobs 4` fast **406s**（原 ~1038s）；full **120/120（874.7s）**（原 ~1266s）；超时套件串行重试；见 `docs/GATE-PERF-AUDIT.md` |

## 0.1.45 增量：门禁构建缓存 + strict 分片（性能）

| 检查 | 0.1.45 结果 |
|---|---|
| cport 构建缓存 | `tests/_build_cache.py`：`cpp/c` 全量 .c/.h + gcc 版本 + flags 的 SHA-256 键；`tmp/build_cache/`，flock 只构建一次；10 个 cport 套件共享。`parse` 冷 3.9s / 热 **0.3s**（原 46–62s） |
| strict 分片 | `cpp_oracle_strict.py --shard k/4`：4 进程、输出/guest libs 隔离；分片内 L2 串行避免过订阅；strict ~334–410s → **193–269s** |
| fast | `--jobs 4 --fast` **194.7s**（107/107；原 ~1038s） |
| full | `--jobs 4` **364.2s，120/120**（原 1266.5s，**3.5×**） |
| 说明 | 慢因=重复 gcc 构建/strict 串行/逐例进程，不是 Python 代替 shell hook；详见 `docs/GATE-PERF-AUDIT.md` |

## 0.1.46 增量：门禁热跑 65s（性能，无语义变更）

| 检查 | 0.1.46 结果 |
|---|---|
| 步帽根因 | golden/dual 的故意陷入用例跑满 C VM 默认 5000 万步；对齐 PyVM 后 golden **163s → 0.39s**、dual **48.5s → 3.2s** |
| 内部并行 | 浮点 libc、L6、cport ASAN、A/M 差分、深度契约各自 4 路；`_bootstrap.run_dir()` 加锁（修多线程重复 rmtree 假分歧） |
| 观测缓存 | strict `guest_run/clang_run/clang_c_run` 与 float 每 call 结果按「源码+库+工具链内容+flags」缓存；`TRV_ORACLE_CACHE=0`/`TRV_FLOAT_CACHE=0` 强制冷跑 |
| 宿主 cc 缓存 | `_build_cache.build_host_cc`：cc 源码+gcc 版本哈希，9 套件共享；pp 8.3→0.3s、scope 1.9→0.2s |
| 调度 | 重套件先发 + `TRV_SUITE_JOBS` 内外层协调；pre-commit `--fast`、pre-push full |
| CI | `.github/workflows/ci.yml` 加 actions/cache（工具链源码 hash + OS/arch）与 `--jobs 4`；首次仍冷跑 |
| fast | `--jobs 4 --fast` 热 **49.7s**（107/107）；冷 **63.6s** |
| full | `--jobs 4` 热 **65.1s，120/120**；冷 **283.8s，120/120** |
| strict | 单分片冷 88.7s / 热 **2.2s**；4 分片冷 180s / 热 **2.9s** |
| 说明 | 缓存键含 trirv_cc/VM/shim/头文件/clang 版本；值仍逐项与 oracle 比对。冷跑完整编译执行，热跑只跳过相同输入+工具链的重复编译/执行。详见 `docs/GATE-PERF-AUDIT.md` §8 |

## 1. 验收证据（0.1.31 基线）

| 检查 | 结果 |
|---|---|
| 构建 | **BUILD OK，223,035 B**（37 个 cpp/c/*.c + 4 个运行库/shim；0.1.32 为 234,119 B） |
| `--version` | `tricpp 0.1.9`（0.1.30 为空串） |
| `selftest-types` | `types 自检：7 PASS / 0 FAIL`（0.1.30 计数乱码） |
| `selftest-units` | `units: 15 PASS / 0 FAIL`（0.1.30 多项 FAIL） |
| ABI 探针 | `sizeof(int/long/llong/short/char/ptr)=9/9/9/9/1/9`；`short s=70000` 不窄化 |
| L2 正例 | **46/46 与 `cpp/transpiler.py` 产物逐字节恒等** |
| L2 反例 | **28/28 `[类]+码` 一致** |
| 主路线对照 | trirv_cc 列 L2 46/28/0、cpp e2e 153/153，无回归 |

复现：

```
python3 tests/trirv_selfhost_l2_tcc.py     # 门禁套件（慢）
python3 tools/selfhost_tcc_column.py       # 同一验收的独立入口
```

套件会检查 `tinycc/trirv-tcc` 是否新于后端源码；过期则
`make -C tinycc trirv-tcc` 重建，拒绝旧二进制假绿。

## 2. 关闭的两个语义根因

### 2.1 varargs：spike 桩 → 9-tryte 槽真实现

- `tcctok.h` 的 TRIRV 分支恢复 `__builtin_va_arg` token；`tccdefs.h`
  只保留 `typedef char *__builtin_va_list`，不再用源码宏模拟；`tccpp`
  在预定义末尾显式 `#undef __builtin_va_start/__builtin_va_arg`，避免
  通用分支宏先于 token 展开。
- `gfunc_prolog`：具名参数仍按声明顺序向下排（`&b = &a - 9`）；
  变参函数把 a[areg..7] 逐个 spill 到 `&last - 9` 起的 9-tryte 槽，
  `func_va_list_ofs` 指向首变参槽。
- `gen_va_start`：把首变参槽地址作为 `char*` 值写入 `ap`。
- `gen_va_arg`：`r1 = *ap`（当前变参槽地址）→ `*ap = r1 + 9` →
  struct 类型再 `LW r1,0(r1)` 取槽内地址（Phase V）→
  按类型从 `r1` 读；寄存器活跃性由 `gv(RC_INT)` 保证。
- 验收：`va1/va3/vastart` 最小用例 42；printf/snprintf 系列计数与
  字符串恢复正常（`--version`/selftest 即变参路径）。

### 2.2 `VT_LLOCAL`：多一层解引用

`tri_addr_base` 对「栈槽里存目标指针」的 `VT_LLOCAL` 形态原先：

```
LW t0, fc(s0)     # 取指针
LW t0, 0(t0)      # 错：又按指针取了一次值
```

调用方 `load()/store()` 还会在 `base+fc` 上再加载/存储一次，于是
结构体指针成员访问**多解一层引用**：`md->b` 读成 `md->b->k`。表现为
tricpp 解析类方法时 `body` 指针字段读成块节点 kind（19），方法体语句
列表变 kind=0，所有类方法报 `[SemaError] E0: 未知语句`。

修复：`VT_LLOCAL` 在 `tri_addr_base` 中**恰好做一次指针加载**——
小偏移 `LW t0, fc(s0)`；大偏移先把 `s0+fc` 物化进 t0，再
`LW t0,0(t0)`；返回 t0、`fc=0`，值加载/存储由调用方完成。与上游
riscv64 后端语义一致。修复后方法节点 `k=26`、`b` 为真实块指针，
方法体 sema 通过。

### 2.3 short 数据模型收口

0.1.30 报告的「int/long 32 位」经实测已不成立：`type_size` 的 TRIRV
分支早已把 int/float/long long/double 定为 9 tryte。真正残留的是
`short`——tri-tcc 沿用上游 `VT_SHORT=2 tryte`，而 trirv_cc 的
`short` 与 `int` 同为 45-trit 单宽（方言 ABI §4：char 占 1，其余占 9）。
修复：`parse_btype` 收尾处把源码级 `short/short int` 提升为 `int`
（`_BitInt` 容器除外；`long short` 等冲突检查仍在循环内完成）。
实测 `sizeof(short)=9` 且 `short s=70000` 不窄化，与 trirv_cc 一致。

## 3. 适配层与构建

- `cpp/c/port_tcc/`：`stdio.h`（先含 `<stdarg.h>` 再包 port 头）、
  stdlib/string/ctype/stddef/stdint/unistd/signal/sys/wait 包装、
  `syscall_shim.c`（`__tri_syscall` → openat/close/lseek/read/write/
  write8/brk/exit，syscall 号与 trirv_cc 一致）。
- 构建宏：`-DNULL=0 -Dsize_t=unsigned -Dbool=int -Dtrue=1 -Dfalse=0
  -D__TRIRV__=1`（对齐 trirv_cc 预定义）。
- 源码可移植性拆分（语义不变）：两处 >8 实参调用拆为 ≤8
  （`cpp_sema_dump.c` 16 参 printf、`cpp_lower_vtbl.c` 9 参 lo_printf）。
- 构建命令：

```
tinycc/trirv-tcc -nostdlib -DNULL=0 -Dsize_t=unsigned -Dbool=int \
  -Dtrue=1 -Dfalse=0 -D__TRIRV__=1 \
  -I cpp/c/port_tcc -I cpp/c -I tinycc/include \
  cpp/c/*.c cpp/c/port/tri_port_rt.c cc/trirv_libc.c cc/trirv_musl.c \
  cpp/c/port_tcc/syscall_shim.c -o tmp/tcc_column/tricpp_tcc.trv
```

## 4. 剩余边界（0.1.37 后审计更新）

T1/T2/T3 运行时语义、T4/T5/T6a 已关闭。审计后仍待：

1. **T6b guest tri-tcc 自举**：不是「补 errno.h」；先要语言面
   （tcc 自身源 `unsigned __int128` 60 处 + `tcc.h` 位域），再要
   guest libc/OS 面与静态链接/bootstrap。独立多阶段工程，见 §0.1.37 后审计。
2. **trirv_cc 大整数 case（0.1.38 已修）**：`N_CASE` 存 45-trit
   `numw`，分发走 `load_imm128`；2^31/2^63/2^64−1/2^64/3^45−1 全部
   正确；非字面量 case 常量明确拒绝，回归 `trirv_cc_case_const.py`
   11/11。tri-tcc >2^64 仍拒绝
   （CValue 64-bit 槽），属第二列已知限制。
3. **数组长度（0.1.39/0.1.44 两列均已修）**：trirv_cc 与 tri-tcc 都
   只接受正整数字面量/常量、单对象 ≤3^14、逐维乘积检查；
   2^31..3^45−1/负值/多维溢出编译期拒绝。tri-tcc 同时补向上栈 ABI
   （262144 起）与全局数据 ≤262144，见 §0.1.44。
4. **tri-tcc 大字面量常量上下文**：case/enum >2^64 明确拒绝
   （`expr_const64` 对 BIGLIT 拒绝）；128-bit 常量折叠未做。
   trirv_cc 的 enum 已支持到 3^45−1，不受此限。
5. **大字面量→浮点转换**：明确拒绝（`(double)big`）。

C++ 前端子集边界（函数模板全特化、类模板偏特化、非类型模板参数、
变参模板、constexpr、lambda、decltype、auto、模板递归、显式实例化、
switch/enum/数组）实测 14/14 明确拒绝，无静默过收；仅诊断措辞偏通用。

已知按值语义边界（0.1.40 L7 探针）：**带用户拷贝构造/析构的类按值
传参**不能走普通 C 结构复制（`take(T a)` 探针 5 vs clang 50；参数
dtor 也未建模）。0.1.42 起前端**显式 E0 拒绝**，不再静默错值；
普通类按值传参仍支持，普通拷贝初始化 `T b=a` 仍调用用户 copy ctor。
exact support 需 callee pointer-arg + 局部 copy ctor + 参数 dtor，
列为后续 ABI 级任务。

已知**参考列偏差**（不以 trirv_cc 错值改 tcc 正确语义）：
`big u` 直接除时 trirv_cc 忽略 `u`（tcc 给 C 正确无符号结果）；
`(char)big` trirv_cc 走 8-bit（tcc 按 ABI mod-243 给 242）。
大字面量 `case` 的 trirv_cc 问题已升级为上述第 2 条主路线缺口，
不再归为「参考列偏差」。

这些边界不影响「cpp 前端第二列」验收；通用 TriRV C 编译器还差
T4/T5/T6（见 `docs/TCC-BACKEND-PLAN.md`）。

## 5. oracle 全面化（0.1.40 已实现 L0–L7）

| 层 | 覆盖 | 现状（0.1.40） | 下一步 |
|---|---|---|---|
| L0 产物恒等 | Python/C/tri-tcc 字节一致 | 已有 57/33 | 保持 |
| L1 观测面 | exit + stdout + stderr（归一） | exit+stdout；stdout 仍 0/57 非空 | stderr/路径/地址归一；补输出型用例 |
| L2 检查点 | 中间状态/滚动校验和 | 4×校验和：51 same/1 UB/5 skip | probe 输出、更多检查点 |
| L3 三路语义 | clang(C++) vs clang(生成 C) vs VM | 53 same/2 model/1 fail/1 UB | 宿主 shim 后仅 test31 目标模型 fail |
| L4 负例对齐 | 前端拒绝 vs clang 拒绝 | 26 agree/7 subset/0 review | 保持白名单显式化 |
| L5 优化/UB | -O0/-O2/-Os + UBSan/ASan | 55 自洽/1 UB；ASan 待入 | ASan、按用例分类 |
| L6 差分模糊 | 随机子集程序 1k–10k | 门禁 64/本地 300，0 REAL_DIFF | 语法生成器扩到 1k–10k |
| L7 跨后端 | Python vs trirv_cc vs tri-tcc 运行输出 | **57/57 一致** | 保持；tri-tcc 死代码后端 bug 待根修 |

不可全面覆盖（必须分类而非强求相等）：

- **目标模型**：int=45-trit vs host 32-bit、指针宽度、char=1 tryte、
  exit 8-bit 截断、结构布局/ABI；
- **UB**：除零（有意 trap）、有符号溢出、移位、越界、未初始化、
  空指针；clang -O2/UBSan 会改变结果；
- **实现定义/未指定**：求值顺序、padding、有符号右移、char 符号；
- **宿主/guest libc**：printf 格式、缓冲、文件 API。

结论：可以把「声明子集 + 有定义行为」的观测面做到很宽（多层 +
随机差分），但不能把任意 C++ 程序的语义等价当作 oracle 目标。
