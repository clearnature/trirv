# ADR-60：纯 trit CSR 表示（待议；原指令称 ADR-26 的编号冲突说明）

状态：**待议**（v2.0 或后续；v1.0 不采用）；**编号 ADR-60 已于 2027-01-01 获用户接受**
日期：2027-01-01
关联：[特权架构规范 v1.0](trirv-privileged-spec-v1.0.md)（§13/附录 A）、[契约审查 D-02](isa/trirv-isa-contract-review.md)、[ADR-01 v2](ADR-01-v2-trit40.md)、[DECISIONS.md](DECISIONS.md)。

> **编号冲突说明（必须保留）**：用户 2027-01-01 的 D-02 判决把本议题称为“ADR-26”；但本仓库 `docs/DECISIONS.md` 现有 **ADR-26 已是「TF40 libm」**（状态 ✅）。ADR 编号不得复用/覆盖，故本文件记作 **ADR-60**（当前最高 ADR-59 之后的下一个可用号）；**用户 2027-01-01 已接受 ADR-60 编号**；**既有 ADR-26 内容与引用不改**。本文件不改变 D-02 的判决：v1.0 维持二进制位布局。

## 背景（D-02）

- 现行 v1.0 特权规范采用**二进制位布局**：`mstatus.MIE=1<<3`、`MPIE=1<<4`、`MPP=bits[12:11]`、`CAUSE_MTIMER=(1<<63)|7`、`priv∈{0,3}`；`misa=0x301` 使用二进制位图（见特权规范 §11）。
- 上一轮对话草案曾提出**纯 trit CSR** 设计（未随仓库落盘）：`mstatus` per-trit 字段（含 FS 1 trit 三态、XS 等）、`satp/hgatp = 28T PPN + 10T ASID + 2T MODE`、`pmpaddr` NAPO3（`[39:36]=k=log₃(size)`，低 `k` trit 为 0）、`pmpcfg.L` 三态、`CAUSE_INT_FLAG=2×3^39`、`priv` 2-trit `(V, mode)`、`misa` trit 字段等；并留有 7 处补钉（见特权规范附录 A）。
- **D-02 判决**：v1.0 不采用纯 trit CSR；保持现行二进制位布局；纯 trit CSR 作为本 ADR 待议（v2.0 或后续）。本文件只做候选设计登记，不是规范条款、不是实现依据。

## 待议问题（若重启本议题必须全部回答）

1. **是否引入纯 trit CSR**：收益（三值表达/位掩码一致）与代价（破坏所有 CSR 测试、`mstatus`/`CAUSE`/`priv` 迁移、固件/ABI/工具链）的量化比较。
2. **字段映射**：`mstatus`（含 UXL/SXL、XS/FS）、`misa`、`satp`/`hgatp`（28T/10T/2T 或替代）、`pmpaddr` NAPO3、`pmpcfg.L` 三态、`priv`/`V` 编码、`CAUSE` 中断位（`2×3^39`）的完整布局与保留位/WARL 规则。
3. **迁移清单**：旧二进制位 → 新 trit 字段的逐字段对应；旧→新 `priv`/`V`、`mstatus`、`CAUSE`、`satp/hgatp`、PMP 等迁移；所有 CSR 测试/固件/ABI/文档的迁移批次与回滚方案。
4. **7 处补钉**（原草案）：UXL/SXL 拆分、XS 4 态 vs 3 态、pmpcfg.L 自定义、NAPO3 base 低位 0、`satp.MODE=4`（SvB39）、`misa` 位置/编码、`hgatp.PPN` 3 页对齐与不对齐行为。
5. **生成的代码定义**：若采纳，需同步建立/更新 `isa/isa.py`、`csr_defs.py`（当前不存在）、`priv_defs.py`（当前不存在）、`isa/gen_isa_h.py`、`vm/c/vm.c`/`vm/vm.py` 与测试（本轮纯 docs，均未改）。

## 现状与下一步

- **v1.0**：继续使用二进制位布局；本 ADR 不阻塞 v1.0；misa 按特权规范 §11 的二进制位图。
- **v2.0 立项时**：先补实验/量化评估，再按本 ADR 的待议问题逐项决策；`docs/DECISIONS.md` 的 ADR 索引需补最终编号（ADR-60 或用户确认号）与本文件的对应。
- 相关的 v2.0 讨论项（TC IALIGN 方案 A、空洞 trap F9/F10、misaligned、多核 aq/rl 等）也在特权规范 §13 汇总，均不进入 v1.0 强制条款。
