# 定长表生命周期（分配段 / 写入段 / 读取段 / 清尾段 / 超限行为）

状态：2026-12-10 建，行号取自 `6df1b58` 的 `cc/trirv_cc.c`。对应不变量：G-1（定长表不得静默丢条，[`INVARIANTS.md`](../INVARIANTS.md) §一）、
H-2（定长表引用 ≤ 容量）。硬门禁：[`G-M3-3`](../hard-gates.md)。

**为什么要有这张图**：DEF-PARAM-01（形参 >32 编译器越界写）和 VOLP 静默丢条的根因不是「表太小」，是没人写得清
每张表在哪个阶段写、哪个阶段读、什么时候清。键的有效期与清尾时机画出来，超限行为逐张标出来。

## 时间轴

```text
 函数定义（parse）
 │
 ├─ 形参表 ptypes / params / padts      malloc，公共容量 pcap = 32          L6809–6813
 │    每读一个形参：先判 nparams >= pcap → 三张表同步翻倍（内存不足 exit 125） L6824–6831
 │    每读一个 volatile 形参：VOLP += (函数, 下标)（按需翻容）               L6869 / 6920 / 6944
 │    形参表读完：padts → memcpy 进 ptypes_adt → free                       L6953–6956
 │
 ├─ 函数体 parse_block                   L7013
│    每个带 _Alignas 的局部 static：ALND += (声明, 下标, 对齐)             alnd_add（原 4288）
│                                                                        （ALND 已改堆上按需翻容：CAPALND + ALND_PEAK）
 │
 ├─ hoist_static_walk：局部 static 提升为全局，读 ALND 写进 Global.align   L7016 → alnd_of 4291 @ L7114
 │    紧接着 NALND = 0（键是局部声明 Node*，随后可能被复用，必须清尾）       L7018
 │
 └─ lower_function_now（能立即下降的函数在 L7035 进入）
      gen_func：读 VOLP，给形参局部变量套 volatile                        L10726 → vol_param_of 4284
      下降结束：volp_drop_fn(本函数)、vmt_drop_fn(本函数)                   L11713 / L11712
```

## 逐表对照

| 表 | 分配 | 写入 | 超限行为 | 读取 | 清尾 / 释放 | 状态 | 机检 |
|---|---|---|---|---|---|---|---|
| 形参名表 `params` | 函数定义起点，`pcap=32`（6811） | 6870 / 6921 / 6945 | 同步翻倍（6824–6831），内存不足 `exit(125)` | 生成期建形参局部变量（10723）；TRVO 导出（12850） | 属 `f->fx`，随函数负载 | 动态扩容 | `trirv_cc_param_count.py`（形参 8 → 200） |
| 形参类型串表 `ptypes` | 同上（6810） | 同上 | 同上 | 同上 | 同上 | 动态扩容 | 同上 |
| 形参语义类型表 `padts` | 同上，函数内局部（6812） | 6836 / 6875 / 6918 / 6947 | 同上 | 6953 `memcpy` 进 `ptypes_adt` | 6956 `free` | 动态扩容 | 同上 |
| volatile 形参表 `VOLP` | 堆，`vol_param_add` 首次按需 | 6869 / 6920 / 6944 | 翻容（4269） | 生成期 10726 | 函数下降完 `volp_drop_fn`（4279 @ 11713） | 动态扩容 | `trirv_cc_param_count.py`（130 个 volatile 形参的峰值） |
| `_Alignas` 局部 static 表 `ALND`（原静态数组 256） | 堆上按需翻容（首次 256，翻倍） | `alnd_add` | 超限翻倍 + `ALND_PEAK` 高水位；内存不足诚实报错（不静默丢） | `alnd_of` | `NALND=0`（每个函数 hoist 后；键是局部声明 `Node*`） | **已修（DEF-ALND-01，2026-12-11；ADR-55）** | `tests/trirv_cc_alnd.py`（8/256/257/300/513 个的 VM 实跑对齐 + 峰值；3 例变异红自证） |
| `.trvo` 导入的形参表 | 导入时先按到达顺序收进动态数组（`tvo_param_parse` + `TvoPRec`，13778–13921） | `ENDFUNC` 核对下标恰为 `0..n-1` 后按实际个数建表 | 缺号 / 重号 / 越界 / 坏记录 = link error 硬退出，不静默丢条 | —— | —— | **已修（DEF-TRVO-PARAM-01，2026-12-10；账本 75）** | `tests/trirv_cc_trvo_param.py`（32/33/40/100 形参导出 + 链接 + 运行；坏记录硬报错） |
| 函数式宏形参名表 16 | 定长 | 预处理 | 硬报错 `too many macro parameters` | —— | —— | 合规（能力上限） | `trirv_cc_param_count.py`（`macro_params_16_ok` / `17_hard_error`） |
| 初始化引擎的五处上限 | —— | —— | 全部硬报错 | —— | —— | 合规 | `trirv_cc_init_matrix.py`（边界 16 + 能力上限 3） |
| 变长数组形参侧表 VMT（VOLP 的同族） | 堆 | —— | 动态扩容（M3-04 批 2a–2d） | 生成期 | `vmt_drop_fn`（11712） | 动态扩容 | `trirv_cc_vmt_param.py` 等 |

这张表只列查过的；没做全量普查。新表入表时按 G-1 检查并登记一行。

## 两个已结项

### DEF-ALND-01（2026-12-11 已修，ADR-55）

`_Alignas` 局部 static 超过 256 个时，第 257 个起静默丢对齐（实测 300 个时第 296 个的地址已不是 18 的倍数）。
用户裁决二选一取**扩容**——与 VOLP 同法：堆上按需翻容（首次 256、翻倍），加 `CAPALND` 与 `ALND_PEAK`；
内存不足诚实报错。不改 `alnd_of` 的读法，不改每个函数 hoist 后 `SYM.NALND=0` 的清尾纪律。
机检：`tests/trirv_cc_alnd.py`（257/300/513 个 `_Alignas(18)` static 逐地址 VM 实跑 + 峰值探针 +
三例变异红自证）。架构决策见 [`ADR-55-ALND-DYNAMIC.md`](../ADR-55-ALND-DYNAMIC.md)。

### DEF-TRVO-PARAM-01（2026-12-10 已修；账本 75）

`_Alignas` 之外的另一张历史定长表。修前：`.trvo` 导入路径「超过 32 个就硬报错」，而导出侧不拦——编译器能编 200 个形参的函数并导出，同一个单元再 `-l` 导入时被拒。修前探针（两侧对照，非当前行为）：

| 形参个数 | 宿主退出码 | 导出 `.trvo` | 导入并链接 | VM 退出码 |
|---|---|---|---|---|
| 32 | 132 | rc=0 | rc=0 | 132（一致） |
| 33 | 133 | rc=0 | **rc=1** `link error: …33.trvo：f 的形参数超过 32` | —— |
| 40 | 140 | rc=0 | **rc=1** 同上 | —— |
| 100 | 200 | rc=0 | **rc=1** 同上 | —— |

**修法（账本 75，2026-12-10）**：`tvo_import` 的 PARAM 分支去掉 `pi>=32` 遗留上限；新增 `tvo_param_parse` + `TvoPRec`，记录按到达顺序先收进动态数组，`ENDFUNC` 时核对下标恰为 `0..n-1`（缺号 / 重号 / 越界 / 坏记录 = link error 硬退出、不留产物），再按实际个数建表；PARAM 分支的坏记录从 `continue` 静默丢改为硬报错，与 GLOB 分支纪律对齐。机检 `tests/trirv_cc_trvo_param.py` 26/0；旧编译器（`b4b5ac6`）跑新测试 13 PASS / 10 FAIL，命中两缺陷核心。
