# Guest ABI Phase S/V 与 A2/A3 收口（2026-12-03）

状态：已实现并通过门禁；自举链重建见 A4 记录。

## 1. Phase S：setjmp/longjmp

### 1.1 根因

普通 C 函数包装的 `setjmp` 会把返回地址指向包装函数自身。VM 在
`setjmp` syscall 保存的是 **包装函数帧**；`longjmp` 恢复后只能回到包装
函数，不能回到调用者，实证为 `setjmp` 返回 0 后 `longjmp` 执行，
guest 仍 exit=111。

### 1.2 方案：调用点宏 + VM 上下文 syscall

`cpp/c/port_tcc/setjmp.h`：

```c
typedef struct { long data[64]; } jmp_buf[1];
extern long __tri_syscall(long,long,long,long,long,long,long);
#define setjmp(env) ((int)__tri_syscall(5100, (long)(env), 0,0,0,0,0))
void longjmp(jmp_buf, int);
```

- `setjmp` 宏在**调用者现场**触发 syscall 5100，VM 保存 x0..x31 + PC；
- `longjmp` 是普通函数，只触发 syscall 5101；VM 从 jmp_buf 恢复
  寄存器/PC，prelude 的 `JALR ra` 回到 setjmp 调用点之后；
- 返回值：`longjmp(env, v)` 恢复后表达式返回 `v ? v : 1`；
- jmp_buf 64 字，实际使用 33 字（32 regs + PC）。

VM 侧（`vm/trirv_vm.c`）：`SYS_TRI_SETJMP=5100`、`SYS_TRI_LONGJMP=5101`，
边界检查 `a0+33*9 <= MEMSZ`，非法地址返回 `E_INVAL`。

### 1.3 验收

`tests/trirv_guest_abi_subset.py`：

- 简单往返 `setjmp→longjmp(env,7)`：exit 7；
- 16 层递归 + 每层 int/double 局部值 + main 的 32 字 int 数组与
  16 字 double 数组 canary：`longjmp(env,42)` 后 exit 42，全部匹配；
- 64 轮随机深度/返回值 fuzz，含 double 局部数组与标量；
- 每个用例编译两次并比较 SHA，再执行两次。
- 既有 T2 变参/ABI 套件不回归。

## 2. Phase V：变参 struct 按值

### 2.1 ABI 约定

`gfunc_call` 的变参参数块中，每个显式实参占一个 9-tryte 槽：

- 标量：槽内直接是值；
- struct：槽内是**结构体地址**（`gaddrof` 后存指针）。

`gen_va_arg` 因此必须：

1. 从 `ap` 取出当前槽地址 `r1`；
2. `*ap = r1 + 9`（先前进，且不得用可能等于 r1 的固定 scratch）；
3. 若 `t` 是 struct，再 `LW r1, 0(r1)` 得到结构体地址；
4. 返回 `r1 | VT_LVAL`，类型 `*t`。

修复了两个真实缺陷：

- **固定 scratch 自踩**：旧代码 `TRI_ADDI(T1, r1, 9)`，当 `r1==T1`
  时把结果左值指针改成下一槽；改为就地在 r1 上 +9/−9；
- **先解引用后前进**：struct 若先 `LW` 再 `+9`，ap 会变成“结构体字段
  值 + 9”；调整为先推进 ap，再解引用槽内地址。

### 2.2 验收

`struct P{int a,b;}`、`struct Q{int x,y,z;}`：

- `va_arg(ap, struct P)` 得到 5/7；
- `va_arg(ap, struct P*)` 仍得到指针并解引用；
- 混合序列 `int, struct P, long long, struct Q, int` 全部值正确（exit 0）；
- `double` 变参 + 12 组随机布局 fuzz 全部正确；
- guest `qsort` 结构体回调 64 元素排序/元素保持/回调次数通过；
- 24 层嵌套 `#include` 编译运行 exit 24；
- `int+long long`、10 个 int 等既有 T2 用例不回归。

## 3. A2.4 malloc 压力

旧探针“800 次挂死”未能归因于 allocator。最小复现显示：索引 99 最初
`malloc(15)`，探针在 `n<18` 时从未初始化 `p[1]`，后来 realloc 到 289
却把未初始化的 `p[1]` 当 canary，产生伪失败。修正探针为“每次新有效
区初始化”后：

- 32 seeds × 2000 次 malloc/realloc/free 随机混合：exit 0；
- 1 × 100,000 次随机分配/释放/重分配：exit 0；
- 1,200 块批量分配/同序释放/逆序释放/隔块释放：exit 0；
- 未发现 free-list 环、双 free 或 realloc 拷贝缺陷。

`tests/trirv_guest_abi_subset.py` 保留 32×2000 与 1×100000 压力用例。

## 4. A3 C11/C23 目标集

语料 `tests/corpus/c11_c23/`，期望 `expectations.json`，runner
`tools/c11_c23_probe.py`，门禁 `tests/trirv_c11_c23.py`。

15 正例（C11/C23 档）+ 3 拒绝：

| # | 特性 | 结果 |
|---|---|---|
| 01 | `_Static_assert` | exit 0 |
| 02 | `_Generic`（含控制表达式不求值） | exit 0 |
| 03 | `_Alignas` 原始对齐/lcm（9/16/8/3） | exit 0 |
| 04 | `_Alignof`（char=1/int=9/llong=9） | exit 0 |
| 05 | 匿名 struct/union | exit 0 |
| 06 | 柔性数组成员 | exit 0 |
| 07 | 指定初始化 | exit 0 |
| 08 | 复合字面量 | exit 0 |
| 09 | `typeof` | exit 0 |
| 10 | `typeof_unqual` | exit 0 |
| 11 | `nullptr`/`nullptr_t`（`sizeof(nullptr)=9`） | exit 0 |
| 12 | 数字分隔符 | exit 0 |
| 13 | 二进制字面量 | exit 0 |
| 14 | C23 `bool/auto/constexpr/static_assert` | exit 0 |
| 93 | `_BitInt(5/4/…)/struct/sizeof` | exit 0 |

拒绝例：

- `_Complex` → `_Complex is not yet supported`；
- `_BitInt(65)` → `bit-precise integer type '_BitInt(65)' is not supported: the maximum width is 64`。

已知目标限制（未写入正向断言）：

- `_Alignas` 已按目标 ABI 实现：原始字节对齐 + lcm 保留自然/ABI 对齐；
  `_Alignas(9)`、`_Alignas(16) int`（lcm=144）、`_Alignas(8) char`
  （成员 lcm=72）及 TRVOBJ 多 TU 段对齐均入 `03_alignas.c` 与
  `trirv_tcc_multi_tu.py`。
- TriRV 目标拒绝全部 `_BitInt`（含 ≤64）；C23-SUPPORT.md 的 ≤64 支持
  属宿主后端能力，不适用于本目标。

## 5. 复跑命令

```sh
python3 tests/trirv_guest_abi_subset.py
python3 tools/c11_c23_probe.py --strict
python3 tests/run_all_tests.py --only guest_abi_subset
python3 tests/run_all_tests.py --only c11_c23
```

## 6. A4 自举链（2026-12-03）

新 host tri-tcc 构建的 guest seed：

| 产物 | 大小 | SHA256 |
|---|---:|---|
| `nc_v26` | 741,135 B | `ce87827b77036d4e2d3d9e6b35d61448c7e821d4a96fce4acf92e3ce52cf34d2` |
| `parallel1_v26`（jobs8） | 815,900 B | `10cae833a1d80a7a45dad03ffb710c580663791369dc254c482e1c508e8351a0` |
| `parallel2_v26`（jobs4） | 815,900 B | 同上 |
| `parallel3_v26`（jobs4） | 815,900 B | 同上 |

`parallel1 ≡ parallel2 ≡ parallel3` 三代逐字节固定点成立；三代
`--version` 均输出 `tcc version 0.9.28rc (TriRV Linux)`，样例编译
exit 7。parallel2/3 由 parallel1 各以 jobs=4 并发编译，利用 tccgen
单线程长尾并行收敛。旧链 815,148 B / `dedc20b6…` 保留在 manifest
历史 stages 中。随后 TF45 精确 add/mul 使 guest 常量路径变化，链为
`parallel1_fpfix ≡ parallel2_fpfix ≡ parallel3_fpfix` = 815,900 B /
`dd592cd7…`。R2–R4（精确 div/sqrt/wide-gap、alignas、native）后
链为 **818,532 B / `4ca3221d…`**，seed `nc_v28` 743,749 B / `fcd5dfc8…`。
R5–R6（`_BitInt(N≤64)` + ELF64 ET_REL）后链为
**828,116 B / `ecc0be61…`**，seed `nc_v29` 753,441 B / `89c7b374…`；
`parallel1_r56 ≡ parallel2_r56 ≡ parallel3_r56` 三代固定点。
VLA 后 seed `nc_v30` 754,118 B / `b5b327e6…`；p2/p3/p4 =
**828,793 B / `2867bd60…`**（p1 首代桥接 `a33b5093…`）。
