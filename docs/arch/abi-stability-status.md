# 稳定 ABI 状态（STD-TRV-ABI-01 分层评估，2026-12-17 S3 后）

**结论先写**：**「稳定 ABI」不是单一 milestone，是四层累积；当前只完成最底层（C 侧 ABI 表抽取）。**
本页把四层、依赖链、可先做 / 须等 X1 的工作逐项钉清，避免把「ABI 表已落」误写成「稳定 ABI 已达成」。

> **W3.8 更新（2026-12-23）**：M4-pending 14/14 已清零；C++ 当前子集的 ABI 边界（虚根前缀头/虚表/this/
> 聚合体/符号约定）与 C/C++ 五条边界统一登记在 [`abi-boundary.md`](abi-boundary.md)（G-M4-4 已落地，C++ 当前子集；
> **不是** Itanium C++ 二进制 ABI）。异常展开 ABI 仍按 RFC-M4-01 路径 B 豁免到 M5（17 份 EH TU 登记在
> `M4-pending.md` §待做（M5））；本页 §二依赖链的「C++ 侧 ABI 定义」按 W3.8 更新为「当前子集已定义、EH 待 M5」。

## 一、四层现状

| 层 | 状态 | 事实 / 证据 |
|---|---|---|
| **C 侧 ABI 表抽取** | ✅ 已落地（M3-03 / F5） | [`abi/abi.json`](../../abi/abi.json)（`spec: STD-TRV-ABI-01`，`version: 1`，2026-12-14）+ [`tests/abi_lock.py`](../../tests/abi_lock.py) 三面锁（T 文本 / R 实测 / J 自洽）**40 PASS / 0 FAIL**（`--red` 43/0）；由 M3-03 `f01bc35` 落地（看板 M3-03 行）。表覆盖机器常数、类型度量、聚合体成员偏移、位域黄金例、调用/返回/变参/VLA 约定、诊断码与数组维度上限 |
| **C 侧 ABI 语义完整** | ✅ 已转 M3 并落地（W2.4-F4，2026-12-22） | N-M4-2 调用签名 T7 / N-M4-4 sret T8：`tests/cc_hir_f4_lock.py` 25/0；N-M4-3 `.trvo` 类型字段：`tests/cc_trvo_link.py` 57/0 + `trvo_e2e.py` 36/0；N-M4-1/G-M4-1/2/3 转 M3，见 `M4-pending.md` §W3.8 销项证据 |
| **C++ 侧 ABI** | ◐ 当前子集已定义（W3.8，2026-12-23）；EH 待 M5 | 虚根前缀头 0/9/18、虚表/this/聚合体/符号约定：`docs/arch/abi-boundary.md` §2、`t2b3-vroot-layout.md`、`tests/t2b3_vroot.py` 45/0、`cpp_vcall_agg_ret.py`/`cpp_byvalue_guard.py`；**不是 Itanium 二进制 ABI**；异常展开 ABI 按 RFC-M4-01 路径 B 豁免至 M5（[`rfc/RFC-M4-01-异常展开终结节点.md`](../rfc/RFC-M4-01-异常展开终结节点.md)，17 份 EH TU 登记在 `M4-pending.md` §待做（M5）） |
| **完整跨编译器规范 `STD-TRV-ABI-01`** | ❌ 未开始 | 机器可读 + 版本化 + 跨编译器验证（GCC/LLVM 后端对接用）；现有 `abi/abi.json` 是抽取片段，不是最终规范全文 |

## 二、依赖链：稳定 ABI 在哪一步之后

```text
当前（F3-a 95.3%，X1 未开工，RFC-M4-01 未实现）
  ↓ S3 合流（四本账校准 + 联合门禁）            ← 2026-12-17 已完成
  ↓ 剩余 24 回退处置（快收敛组 / 聚合体 ABI / mul-lit-chain 确认）
  ↓ X1 实现（TRV_CPP_IR=1，IR 直出 T0→T1→T1p→T2 逐字节）
  ↓ X2 分级开闸（T1/T1p/T2）
  ↓ W4 删 cpp/src + transpiler.py
  ↓
【C 侧 ABI 语义完整】M3-10（N-M4-2/3/4 + U3 + G-M4-1）
  ↓ ← 到这一步「C 侧 ABI 稳定」
【C++ 侧 ABI 定义】
  ├── RFC-M4-01 异常展开（已受理，未实现）
  ├── 名字修饰（G-M4-4 C++ 侧）
  ├── 虚表布局
  └── this 指针约定
  ↓
【聚合体 ABI 12 函数（5 标签）】
  ↓
【完整规范 STD-TRV-ABI-01】
  └── 机器可读 + 版本化 + 跨编译器验证
  ↓ ← 到这一步「稳定 ABI 完成」
```

**两个关键节点**：
- **M3-10 完成后 = C 侧 ABI 稳定**（C 编译器自身的 ABI 不变量用 HIR 校验器机检）；
- **M4 收官后 = 完整 ABI 稳定**（C++ 侧 + 跨编译器 + `STD-TRV-ABI-01`）。

**不按日历估期**：每片边际靠 `x1_fallback_classify` 实测（阈值/堆预算动态，G-ALLOC-CLIFF 已实战触发两次）；
X1 未开工、RFC-M4-01 未实现，实现成本依赖 IR 直出 vs C 文本的逐字节对拍结果——尚未测过，凡日期均属臆造。

## 三、剩余回退里的 ABI 相关面（实测，`tmp/x1_classify/rows_mdl.json`）

- **聚合体 ABI 组**：5 个标签（`call-param:agg` 3、`call-ret:agg` 3、`fn:return-type:agg` 3、`fn:sret` 3、
  `var-local:agg` 8）命中 **20 次**、落在 **12 个不同函数**（与快收敛组重叠 3 个：test23 / test77 / test81）；
  清这 5 类标签解锁 9 个函数（回退 24 → 15，覆盖 489 → 498/513 = 97.1%）。**处置（2026-12-18 晚用户裁决推翻旧口径）：进 X1 完成范围**——旧处置「X1 后独立 RFC / milestone」被推翻：
X1 的终态是「IR 直出为唯一路径」（X2 分级开闸通过后 C 文本路径退役，`x1-contract.md` §开关「C 文本路径保留为
基线，直到 X2 分级开闸全部通过」），聚合体 ABI 形态不进 IR 直出则该终态永远到不了；它是渐进覆盖（「还没做」）
不是设计性回退（「层 3」标签只适用于 mul-lit-chain）。**机制更正**：W4 删的是 Python 前端（`cpp/src` +
`transpiler.py`），C 文本路径（`cpp/c` mode 0）W4 后仍在——聚合体函数的编译能力不因 W4 丢失，卡住的是
X2 之后的 C 文本路径退役。注意 HirCall.sret_buf 与 H_S_COPY 已在 HIR（ABI-1a 落地），缺的是调用约定的
生产者+消费者实现；实现批是否需要 RFC-M4-03 以只读盘点结论为准。
- **mul-lit-chain**：`bin:mul-lit-chain` 9 个函数（其中 6 个为 mul-only）。`mul_chain_cost(c)<=12` 仍是
  F3-a 第九片设计边界（`cc/cc.c:10304` 规模守卫 `ac>4096` + 长余数预算；`x*100`/`x*30` 成本 13、
  `x*10` 成本 6 已放行；`hir_dual.mul_lit_chain_fallback` 钉 `x*100` 回退）。**处置：单独确认阈值（是否仍
  成立 / 是否引入大请求悬崖）后，永久设计性回退或撤为独立片 `M3-F3a-MULLIT`。**
- **快收敛组**：8 个标签命中 14 次、落在 9 个函数（solo 仅 3：test45 / test79 / test82）——见
  [`x1-fallback-classify.md`](x1-fallback-classify.md) §三十 的实测口径更正。

## 四、现在就能推进的 ABI 工作（不等 X1）

| 工作 | 内容 | 依赖 |
|---|---|---|
| **STD-TRV-ABI-01 文档框架** | 把 `abi/abi.json` 规范化、版本化——不扩内容，只定版本字段 + 变更历史 + 术语表（见 `docs/rfc/README.md`「ABI 变更类」） | 无 |
| **ABI 变更控制流程** | `docs/rfc/README.md` 已列「ABI 变更类」RFC 规则：ABI 字段增删改先走 RFC，不得绕过表直接改 `abi/abi.json` | 无（本次已写规则） |
| **聚合体 ABI 只读盘点** | 上述 12 个聚合体 ABI 回退函数（`rows_mdl.json` 实证）只读调研，供后续 RFC 立项——不写代码 | 无 |

## 五、必须等 X1 之后的 ABI 工作

- C++ 侧 ABI（名字修饰、虚表布局、`this` 约定）——`tricpp` 尚未直出 IR，C++ 类型系统在 IR 层的形态未定；
- 异常展开 ABI（RFC-M4-01）——条件绑定实现批次：生产者 + 消费者同一提交，失败整批回滚，`cpp_eh_dual.py`
  启用断言 + 逐字节恒等；
- 聚合体 ABI（12 函数）与跨编译器验证（GCC/LLVM 后端对接）——需要 M5。

## 六、关联文档

- 合同：[`x1-contract.md`](x1-contract.md)（三前置 2026-12-17 全满足：F3 已合并、覆盖 489/513 = 95.3%、堆 42.77% ≤ 49%）
- 规范抽取：[`abi/abi.json`](../../abi/abi.json)、[`tests/abi_lock.py`](../../tests/abi_lock.py)
- 并行线状态：[`M3-M4-PARALLEL.md`](../M3-M4-PARALLEL.md) §十二 S3 记录、[`M3-THREAD.md`](../M3-THREAD.md)、[`M4-THREAD.md`](../M4-THREAD.md)
- 待办：M3-10（C 侧语义）、RFC-M4-01（异常展开）、G-M4-4 C++ 侧
