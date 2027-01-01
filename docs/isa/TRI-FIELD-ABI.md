# TriRV 字段/布局 ABI 表（P3，2026-12-01）


> **ADR-01 v2 字长修订注记（2026-12-29）**：XLEN 已由 45 trit 冻结为 **40 trit**（tryte/word 9→8、MOD 3^45→3^40、TF40→TF40 重推），冻结参数表与影响面盘点见 `docs/ADR-01-v2-trit40.md`、`docs/trit40-inventory.md`。本文中 45-trit / 9 tryte / 3^45 等表述属 trit-45 时期历史叙述，暂不改写；凡涉及现行参数处一律以 ADR-01 v2 为准。

状态：设计定稿；二进制 C 位域继续**拒绝**，三进制字段类型待 P5 落地。
关联：`docs/archive/audits/TCC-RADIX-AUDIT.md` §5 P3、`docs/isa/trirv-octet-read-abi.md`、
`tests/tcc_abi_e2e.py`（T4 拒绝用例）。

## 1. 地址与字

| 项 | 值 | 说明 |
|---|---|---|
| 进制 | 3 | 原生三进制 |
| 地址单位 | 1 tryte = 5 trit | 地址按 tryte 递增 |
| 原生字 | 45 trit = 9 tryte | 指针/int/long/long long |
| 字域 | `[0, 3^45)` | 负数 = `3^45 + v`（raw 位模式） |
| 对象对齐 | 9 tryte（ABI 目标） | tri-tcc spike 期间 `align=1`；不改变 sizeof |
| 栈 | 基址 262144，向上增长 | 数据顶 ≤262144 |
| 数据区 | rodata@100 起，data 接后 | bss/common 零初始化不落盘 |

## 2. 类型尺寸（两列一致）

| 类型 | sizeof（tryte） | 备注 |
|---|---|---|
| `char` | 1 | 0..242，无符号 |
| `short` | 9 | 与 int 同宽（方言） |
| `int` | 9 | 45 trit |
| `long` | 9 | 45 trit |
| `long long` | 9 | 45 trit |
| 指针 | 9 | 45-trit 地址 |
| `long double` | 9 | TF40 raw |
| `__tint2` | 4 | 20-trit 窄档（C2 方言特例） |
| octet 视图 | 2 tryte | 8-bit 兼容视图，显式 API |

## 3. 字段分域（禁止隐式走私）

| 域 | 存储 | 运算 | 状态 |
|---|---|---|---|
| 二进制位域 `T a:N` | 不分配 | 不定义 | **拒绝**（T4；`_BitInt` 同） |
| octet 视图 | 2 tryte/octet | `read8/write8/fread8` 显式 API | 已落地（0.1.36） |
| 三进制字段 `_TritInt(N)` | 9 tryte（值语义） | mod 3^N + N-trit 符号，赋值/cast 窄化 | 已落地 P5 v2；字段打包后续 |
| 普通标量 | 9 tryte | 45-trit 模域 | 已落地 |

规则：

1. `T a:N` 不在 TriRV 上静默解释为二进制位域——N bit 在三进制下
   需要 `ceil(N·log₃2)` trit，且 C 的 `& | ^ ~ << >>` 在本方言是
   三值本征，二进制掩码/移位语义不能复用（实测 `1^1=2`、`1<<1=3`、
   `7>>1=2`、`6^3=0`）。
2. 需要二进制布局时走 octet 视图（显式读写），不把 octet 语义
   注入普通 `int`/字段。
3. 需要三进制窄字段时用 P5 的 `_TritInt(N)`；宽度、掩码、符号扩展
   由 N 决定，不复用 C 位域语法。
4. 任何跨域转换必须显式 cast/API；禁止同一 `unsigned a:N` 在不同
   进制目标下改变含义。

## 4. T4 拒绝契约（已测）

- tri-tcc：`tests/tcc_abi_e2e.py` 的 T4 用例，位域/`_BitInt`
  编译期报错，不落产物。
- trirv_cc：同类输入诚实拒绝；`trirv_cc` 错误面套件锁定类码。
- 地址可映射 ≠ 语义可映射：即使把字段地址映射到 tryte，二进制
  位运算仍不能直接复用，因此不提供「静默二进制位域」。

## 5. P5 v2 验收（2026-12-01）

- `_TritInt(N)`：N∈[1,45]，值域 mod 3^N；有符号默认（N-trit 半阈值），
  `unsigned _TritInt(N)` 走无符号 mod；存储统一 9 tryte。
- 窄化：赋值/初始化/显式 cast（mod 3^N + 符号）；算术先按 int 提升。
- 已测：sizeof、5/11/20/45 回绕、负值、unsigned、11→5 转换、int
  提升、指针、结构体字段、数组、全局初值、0/46 拒绝
  （`tests/tcc_tritint.py` 16/16）。
- 未做（不阻塞值语义）：字段打包到 `ceil(N/5)` tryte（需要 2/3-tryte
  等窄容器与逐 N 存取）；`trirv_cc` 方言跟进；两列字节恒等/差分。
- binary view：只经 octet API，不新增隐式位域语义。
