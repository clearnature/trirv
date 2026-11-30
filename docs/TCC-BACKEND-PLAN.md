# tri-tcc 后端专项：架构分析与 TDD 原子计划

> 2026-11-30（0.1.31）。范围：把 `tinycc` 仓 branch `trirv` 的 TriRV
> 后端从「能编 tricpp 的 spike」推进为**语义可对照的第二编译器列**。
> 第二列不替代主路线 `trirv_cc`，而是用独立实现交叉验证 cpp 前端与
> TriRV ABI；任何分歧都必须逐条解释，不能以「能编译」冒充等价。

## 1. 分层与现状

```
C++ 源
  │  tcc 前端（lexer/preprocessor/parser/type system，TCC_TARGET_TRIRV）
  ▼
tcc IR / SValue（VT_LOCAL / VT_LLOCAL / VT_CONST / VT_LVAL …）
  │  tri-gen.c（TriRV 后端：寄存器、地址、调用约定、varargs、浮点）
  ▼
TRV 目标文件/可执行（tri-link.c：符号解析、重定位、TRV1 writer）
  │
  ▼
TriRV VM（45-trit 字 = 9 tryte；Little-endian tryte 地址）
```

| 层 | 关键文件 | 已对齐 | 仍是 spike |
|---|---|---|---|
| 目标宏/尺寸 | `tri-gen.c` TARGET_DEFS_ONLY、`tccgen.c:type_size` | ptr=9、int/float=9、llong/double=9、char=1 | bitfield/_BitInt 容器 |
| 源码类型 | `tccgen.c:parse_btype` | short/short int → int（ABI §4） | — |
| 地址 | `tri-gen.c:tri_addr_base` | VT_LOCAL/LLOCAL/大偏移物化/全局补丁 | 寄存器带偏移（当前显式拒绝） |
| 调用约定 | `gfunc_prolog/epilog` | 参数向下 9-tryte；ra@s0-9、s0@s0-18；大帧物化 | struct 按值、>8 栈实参 |
| varargs | `gfunc_prolog`、`gen_va_start/gen_va_arg` | a[areg..7] spill；ap 向下步进 9 | 无 |
| 链接 | `tri-link.c` | 静态函数前向声明按名回退 | — |
| 浮点 | `tri-gen.c` TF45 | FLW/FSW、rodata 常量池 | 未在第二列语料覆盖 |

## 2. 语义不变量（第二列验收基线）

1. **数据模型**：`sizeof(char)=1`，`sizeof(short|int|long|long long|
   void*)=9`；`short≡int`（不窄化）。同一探针在两列必须逐字符相同。
2. **参数 ABI**：所有实参占 9 tryte，按声明顺序**向下**排
   （`&b = &a - 9`）；返回值在 a0；ra/s0 固定存 `s0-9/s0-18`。
3. **varargs**：`va_list` 指向首个未取 9-tryte 槽；`va_arg` 取后
   `ap -= 9`；被调方负责把寄存器实参 spill 到帧内，调用方不留影子区。
4. **内存**：所有标量 load/store 按 9 tryte（char 1）；指针成员访问
   只解一层引用（`VT_LLOCAL` 一次取址）。
5. **控制流/比较**：使用 SLT/SLTU + 取反；不得把 TriRV `& | ^ ~`
   当二进制位运算使用。
6. **诊断**：反例必须与 Python 原型 `[类]+码` 一致（SemaError 比码，
   Parse/Lex 比类）。

## 3. 本轮已关闭的根因（TDD 证据）

| ID | 缺陷 | 红证据 | 修复 | 绿证据 |
|---|---|---|---|---|
| B1 | `gen_va_start` 是 `tcc_error` 桩 | `--version` 空串、selftest 计数乱码 | 内建 token + 9-tryte spill + gen_va_start/va_arg | va1/va3/vastart=42；tricpp 自检 7/0、15/0 |
| B2 | `VT_LLOCAL` 双 `LW` | 方法体 `md->b` 读成 19，全部 E0 | 恰好一次指针加载 | 方法节点 b 指针正确；L2 46/28/0 |
| B3 | `short=2 tryte` | 探针 short=2 vs trirv_cc=9 | 源码级 short→int | ABI 探针逐项相同；70000 不窄化 |
| B4 | tccdefs 宏遮蔽内建 token | `__builtin_va_arg` 不识别 | tccpp 末尾 `#undef` | 变参编译通过 |
| B5 | 静态函数前向声明未解析 | 最小复现 unresolved | 链接器 UNDEF 快照按名找定义 | 复现编译通过 |
| B6 | 大帧偏移 >±1093 | −1156 断言 | 物化 s0+off / prologue 20 槽 | tricpp 大函数编译通过 |

## 4. TDD 原子任务（未完成项）

> 规则：每个任务先写**会红的差分/探针**，再实现，最后第二列套件绿；
> 一个任务一个可回滚提交。测试统一进
> `tests/trirv_selfhost_l2_tcc.py` 或独立 `tests/trirv_tcc_*.py`。

### T1 struct 按值传参与返回（P0）

- 红测试：`struct P { int x, y; }; int sum(struct P p);`
  两列编译并运行，exit 必须一致；另测返回 struct。
- 实现：`gfunc_prolog` 的 struct 形参按 9-tryte 槽拷贝/取址；
  `gfunc_sret` 与调用方隐藏指针；返回值 >9 tryte 走 sret。
- 验收：第二列套件新增 struct 正例 ≥4；trirv_cc 列同例一致。

### T2 栈实参 >8（P0）

- 红测试：9/10 个整型实参函数，第二列当前报
  `TriRV spike: stack args (>8)`。
- 实现：调用方在 sp 上分配 (n-8)×9 槽并写入；被调方 prologue 从
  `s0+18+...` 读入参；与 varargs spill 区不重叠。
- 验收：9/10/16 实参用例两列 exit 与返回值一致。

### T3 45-trit 字面量全域（P1）

- 红测试：`long x = 2954312706550833698642;`（3^45−1 附近）与
  中间值，编译期常量与运行期打印一致。
- 实现：tcc `CValue` 增加 45-trit 通道（或复用 trirv_cc 的
  `__tri_lit` 词法/编码路径）；常量折叠不得经 64-bit 截断。
- 验收：边界字面量探针两列逐字节/逐值一致。

### T4 bitfield / _BitInt 容器（P2）

- 红测试：`struct { unsigned a:3; unsigned b:5; }` 读写；
  `_BitInt(16)` 往返。
- 实现：把 bitfield 的 `size*8` 位假设改为三进制位宽口径，或明确
  拒绝并给诊断（二选一，不得静默错值）。
- 验收：支持则两列一致；拒绝则诊断类/码一致。

### T5 第二列回归扩容（P1）

- 红测试：把 cpp 语料扩到当前 74 之外（新增 10+ 边界例：默认实参、
  运算符、模板、多继承、异常）并纳入第二列。
- 实现：仅测试与差异归因；发现分歧先修根因，不调期望。
- 验收：第二列 56+/28+，0 FAIL；分歧清零或逐条文档化。

### T6 第二列 hermetic 化（P2）

- 红测试：用 tri-tcc 自编的 tricpp 再编 tricpp（stage2′），
  stage1′≡stage2′ 固定点；运行库同理由 tri-tcc 重建。
- 验收：字节固定点 + 全语料仍绿；不依赖宿主 gcc 产物。

## 5. 门禁与复现

- 套件：`tests/trirv_selfhost_l2_tcc.py`（慢套件；含 tri-tcc 新鲜度
  检查/重建 + ABI 探针 + 46/28 全语料）。
- 工具：`python3 tools/selfhost_tcc_column.py`（同一验收的独立入口）。
- 主路线回归：`tests/trirv_selfhost_l2.py`、`tests/trirv_cpp_frontend_e2e.py`。
- 提交边界：tinycc 仓与 trirv 仓分开提交；第二列验收记录进
  `docs/TCC-SECOND-COLUMN.md`。

## 6. 风险

| # | 风险 | 对策 |
|---|---|---|
| R1 | 为绿而放宽差分口径 | 反例比类+码；正例逐字节；ABI 探针固定字符串 |
| R2 | tri-tcc 旧二进制残留造成假绿 | 套件按 mtime 检查并在必要时 `make` 重建 |
| R3 | short/整数模型再次漂移 | ABI 探针进每次第二列套件，禁止只跑语料 |
| R4 | struct/栈实参改动破坏现有 46/28 | 每任务先跑第二列全量 + 主路线 L2/e2e |
| R5 | 两列实现互相「对齐错误」 | 以 Python 原型 + ABI 文档为第三方基准，不以任一列为真值 |
