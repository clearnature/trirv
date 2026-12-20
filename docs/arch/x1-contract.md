# X1 合同：IR 直出与 C 文本路径的对拍（2026-12-14）

X1 是 M4 的试验轨判据：同一条 C++ 语料，**C 文本路径**（tricpp → 降级 C → trirv_cc → `.trv`）
与 **IR 直出路径**（tricpp → Typed-HIR → 后端 → `.trv`）的最终产物必须逐字节相同，
**除 [`tests/golden/byte-identity-whitelist.yaml`](../../tests/golden/byte-identity-whitelist.yaml)
里显式登记的破口**（2026-12-20 用户裁决的措辞修订；三种「不一致」的归类、四方向盲区与
发现机制见 [`byte-identity-contract.md`](byte-identity-contract.md)）。
本页只定合同，不实现；**运行条件写死为「M3 的 F3（语句/帧槽 IR）合并之后」**——在那之前
直出侧没有语句级 IR，写开关只会拿旧路径与自己比（G-NOT-VACUOUS）。

## 一、开关与判定

| 项 | 值 |
|---|---|
| 开关 | `TRV_CPP_IR=1`（tricpp 进程环境变量；缺省 0 = C 文本路径） |
| 比较对象 | 两条路径生成的 `.trv`（最终链接产物），逐字节；`.trvo` 中间件不作为判据 |
| 语料分级 | T0（无继承/模板/虚函数/异常）、T1（继承）、T1p（模板）、T2（虚函数）、T3（异常） |
| 开闸顺序 | T0 → T1 → T1p → T2；T3 先走 terminate 路径，展开见 RFC-M4-01 |
| 失败口径 | 任一语料字节不同即停，不按「多数相同」放行；C 文本路径同时作为 Golden 基线 |

## 二、启用前置（缺一不可）

1. M3 F3 合并：语句树 + 帧槽 IR + 控制流降级在主干可用；
2. `hir_dual` 对降级 C 语料的启用覆盖达到 **≥95% 函数**（2026-12-17 F3-a-32 MEMBER-DOT-LOCAL 后实测
   **489/513 = 95.3%**，ABI-1a 后 **491/513 = 95.7%**，两轨不等 0、回退 22、UNKNOWN 0，见
   [`x1-fallback-classify.md`](x1-fallback-classify.md) §二十九；2026-12-15 P2 后实测 355/513 = 69.2%；
   合同签发时的 4.5% 是旧读数）——否则直出仍会大面积回退，对拍无意义；
3. 堆：IR 直出路径的增量实测 ≤ F2-b 剩余预算，且峰值 ≤ 49% 暂停带。

## 三、实现边界

- IR 直出只替换 `cpp/c` 的发射端；类型层、语义层、Golden 哈希不动；
- C 文本路径保留为基线，直到 X2 分级开闸全部通过；
- 不在 X1 里改 `thin`/`cc` 的 ABI 或调用约定；任何此类需求走 RFC。

## 四、当前状态

- **T0a 首批已落地（2026-12-17，`4eb4f94`，X1-T0a / RFC-M4-02）**：`TRV_CPP_IR=1`（生产者 `cpp/c/cpp_ir_emit.c`）→ `.hir` → `trirv_cc --hir`（消费者 `cc/cc.c` + `cc/hir.c` `hir_verify` 最小真实现 T1–T5/T9/T10），楔子 `test48_div_zero` 两轨 `.trv` 逐字节相同；`tests/cpp_ir_dual.py` 19/0；堆 22,162,347 = 44.09%（条件 4 修订为行数模型上界×1.2 + 绝对峰值 ≤48.5%）；前置 `hir_dual` 覆盖 491/513 = 95.7%。T0b/T0c/T1/T1p/T2 待后续批。
