# TriRV 安全纵深体系与业界实践对照（2026-12-19；只读盘点——实现落实到 docs）

对照基准：业界「用工程纪律模拟 Rust 安全边界」的四层纵深模型。
结论：**TriRV 已建成第一、三、四层的核心骨架；第二层的 HIR 校验器已有类型状态注解（type_src 四态）
与所有权登记（OWNERSHIP.md + O-1a/b/c），下一可实现增量是 HIR 校验器的「获取/释放配对检查」
与 guest UAF 检测标记（M5-pending 已列）**。

## 一、四层对照表（已落地 ✓ / 部分到位 ◐ / 待做 ✗）

| 层 | 业界实践 | TriRV 对应设施 | 状态 | 落实文件 |
|---|---|---|---|---|
| **1. 安全编码标准** | MISRA C / CERT C / NASA JPL / 禁用函数清单 | `safety_rails.py`（ADR-57）：R-1 禁 setjmp/longjmp 零容忍、R-2 goto 目标标签棘轮 ≤5、R-3 free 后同语句不重用零容忍、R-4 构建告警棘轮 ≤2；`std_lock` L1-L14（禁位运算 / 禁 goto 棘轮 / 禁 strdup / 行数 ≤500 / free 后置空 / _Generic 限定 / 过渡期浮点锁） | ✓ | `tests/safety_rails.py`；`tests/selfhost_std_lock.py`；`docs/hard-gates.md` G-M3-2 |
| **2a. 静态分析（所有权/借用）** | Clang Ownership Attributes + Lifetime Safety Analysis | **所有权登记表** `OWNERSHIP.md`（所有者/借用者/生命周期/违反检测四栏）+ `cc_ownership_lock.py`（A 组 11 组双向对账 = O-1a 完整性；B 组 = O-1b 借用不越界 + ASan 兜底设施核验）+ `cc_hir_l3.py` O-1c 冲突访问检测（HIR 层 3，21 项 + 矩阵 12 例） | ✓ | `docs/OWNERSHIP.md`；`tests/cc_ownership_lock.py`；`tests/cc_hir_l3.py` |
| **2b. 静态分析（类型状态）** | Checked C 的 `_Ptr`/`_Array_ptr` 类型扩展 | **`type_src` 四态标记**（HIR 层 1 的五类判据之一）：区分 TY_SRC_NONE / TY_SRC_ADT / TY_SRC_LDT / TY_SRC_BOTH——值的类型来源阶段，防止已失效值误用 | ✓ | `cc/hir.c` 层 1 `REC_SPEC[]` 表驱动（A16）；`tests/cc_hir_verify_lock.py` E 组 |
| **2c. 静态分析（获取/释放配对）** | Clang 分析器的 malloc/free 配对追踪 | ◐ **HIR 校验器层 2/3 的隐式覆盖**（帧下界 / 标签定义 / 本地标签可解析 + O-1c 冲突访问）——但**未显式实现**「alloc 函数返回值 → 必须有对应 free 调用」的获取/释放配对检查 | ◐ | 隐式：`cc_hir_verify_lock.py` E/F 组 + `cc_hir_l3.py` O-1c；显式配对检查：**待做**（M3-3d-2 或 M5） |
| **3. 运行时检测（安全网）** | ASan / UBSSan / -fstack-protector / -D_FORTIFY_SOURCE | `--san`（ASan/UBSan 全量列）+ gate_fast 六类的 diffid ASan/UBSan 列 + 每批 pre-push 的 `--san` 跑 guest 编译器自身 | ✓ | `tests/run_all_tests.py --san`；`tools/diffid.py` ASan/UBSan 列；`docs/ADR-53` 口径：测的是 trirv_cc 自身 |
| **3b. 运行时检测（guest UAF）** | guest 运行时的 UAF 检测标记（已释放块打标记） | ✗ **未实现**——ADR-53 决策二明确「不内化 guest sanitizer」；完整 ASan 独立立项（M5-pending 已列） | ✗ | `docs/ADR-53-MEMORY-SAFETY-STANCE.md` 决策二；`M5-pending.md` |
| **4. 增量安全（Checked C 思路）** | Checked C 的向后兼容 / 可增量升级 | **`hir_dual` 双轨验证**（HIR 路径 vs C 文本路径逐字节恒等，946/0）+ **`cpp_ir_dual` 双轨**（X1 直出 vs C 降级路径逐字节恒等，597/0）——新路径与旧路径行为恒等，逐步迁移 | ✓ | `tests/hir_dual.py`；`tests/cpp_ir_dual.py`；RFC-M4-02 条件绑定 |
| **4b. 增量安全（编译器硬化）** | GCC/Clang 的 -fstack-protector / -fPIE | ✗ **不适用**——TriRV 目标是三进制 VM（无栈溢出攻击面 / 无地址随机化需求）；guest 程序运行在 VM 沙箱内，硬件硬化选项无对应物 | N/A | —— |

## 二、已落地的安全功能盘点（对稿逐项确认）

| 设施 | 检测什么 | 与 Rust 概念的对应 | 锁/门禁 |
|---|---|---|---|
| `safety_rails.py`（R-1/R-2/R-3/R-4） | 控制流线性 / goto 目标棘轮 / UAF 最典型形态 / 构建告警 | Rust 的编译期控制流保证 + borrow checker 的基本形态 | `--red` 变异自证 |
| `std_lock` L1-L14 | 位运算 / goto / strdup / exit(1) / 行数棘轮 / free 后置空 / _Generic / 浮点锁 | Rust 的 type system（禁隐式转换 / 禁不安全操作） | `tests/selfhost_std_lock.py` |
| `OWNERSHIP.md` + O-1a/b/c | 所有权登记完整性 / 借用不越界 / 冲突访问 | Rust 的 ownership + borrow checker | `tests/cc_ownership_lock.py`（11 组双向对账）+ `tests/cc_hir_l3.py` |
| `type_src` 四态标记 | 类型来源阶段（防止已失效类型被误用） | Rust 的 lifetime annotations（轻量级类型状态） | HIR 层 1 `REC_SPEC[]`（A16 表驱动） |
| ASan/UBSan 列（diffid + --san） | UAF / 缓冲区溢出 / UB（编译器自身） | Rust 的运行时 debug assertion | `tools/diffid.py` + `tests/run_all_tests.py --san` |
| `hir_dual` / `cpp_ir_dual` 双轨 | 新路径（IR）与旧路径（C 文本）行为恒等 | Checked C 的增量迁移哲学 | `tests/hir_dual.py` + `tests/cpp_ir_dual.py` |
| G-NOT-VACUOUS | 防真空：双轨对比必须证明两侧真的执行过 | （Rust 无直接对应——TriRV 特有，防「两条路都走同一条」的假绿） | `tests/hir_dual.py` + `TRV_HIR_EXPR_STATS` |

## 三、可落实的增量步骤与时间点

| # | 增量 | 落实点 | 时间点（对应里程碑） | 优先级 |
|---|---|---|---|---|
| 1 | **HIR 校验器获取/释放配对检查**：为 `alloc` 类函数（`__tri_new` / `malloc`）的返回值在 HIR 校验器里登记「已获取」状态，函数出口检查是否有对应 `free`/`__tri_delete`（或显式登记为「所有权转移」） | HIR 校验器层 2（`hir_verify` 扩展）或层 3（HIR 冲突访问报告器扩展） | M3-3d-2（HIR 层 3 扩展）；或 M5 | 中（ADR-53 决策三「补两样」的范围） |
| 2 | **guest UAF 检测标记**：guest libc 的 `free` 在释放块头打 `0xDEAD` 标记，`malloc` 分配时检查标记 → guest 侧 UAF 检测（不依赖外部 ASan） | `cc/libc.c` 的 `free`/`malloc` 加标记写入/检查 | M5（`M5-pending.md` 的 guest sanitizer 评估销项） | 中（ADR-53 决策二已排期） |
| 3 | **HIR 校验器所有权注解**：为关键函数（分配器 / 资源句柄管理）声明「获取/释放/转移」语义注解，校验器按注解检查配对 | HIR 契约（`cc/hir.h` 注释层）+ 校验器判据 | M5（HIR 契约的 v2 扩展） | 低（层 2/3 的隐式覆盖已够 M3/M4 用） |
| 4 | **Checked C 的 `_Ptr`/`_Array_ptr` 思路**：在 HIR 的 Type 语义上加边界标注，发射期生成边界检查 | HIR Type 扩展 + 后端发射 | M5+ | 低（三进制 VM 无缓冲区溢出攻击面，纯防御性） |
| 5 | **门禁文档的纵深索引**：hard-gates.md 的 G-MEM-1~4 / G-M3-2 / G-NOT-VACUOUS / ADR-57 加一段「四层纵深模型」的索引段 | `docs/hard-gates.md` 增补 | 下一次 hard-gates.md 编辑时（批 C/段 29 同笔） | 低（文档工作） |

## 四、一句话

**TriRV 已建成四层纵深防御的第 1 层（Style-as-Lock 标准纪律）、第 2 层的核心骨架（所有权登记 + type_src 四态 + HIR 校验器两层）、第 3 层的编译器自身检测（ASan/UBSan 门禁列）、第 4 层的增量迁移（hir_dual 双轨恒等）——与业界「Checked C + Clang 分析器 + 硬化编译选项」的路径同构，缺的是第 2 层的显式获取/释放配对检查（M3-3d-2/M5）与第 3 层的 guest UAF 标记（M5 已排期），两者都是 ADR-53 决策范围内已排期的增量，不需要新增架构决策。**
