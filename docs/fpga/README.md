# TriRV FPGA / RTL 验证工作区（`docs/fpga/`）

状态：**待其他智能体真实验证**（2027-01-02 建立；当前 0 份 FPGA 验证报告，仓库无 RTL/FPGA 实现）
定位：4320 CSR 地址域的 **FPGA 原型验证入口**，也是硬核实现（ASIC/MPW）的**前置工作**。数学与软件计算（`isa/isa.py`、PyVM/CVM、`tests/csr_4320_e2e.py`）只是黄金模型，**不能替代 FPGA 上的真实验证**。

> **2027-01-02 v1.0 更正**：现成 FPGA 的 BRAM 是 `2^k` 硬宏，不能改成 `54×80` 物理矩阵。`54×80` 是 **ASIC/MPW 目标拓扑**，不是 FPGA 路径；FPGA 原型期只走现成商用 FPGA 的路线 A（稀疏 CSR LUT/FF）或路线 B（`13b + 4096+512` 双 bank BRAM）。详见 [4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md) §1–§5。

## 1. 文件

| 文件 | 用途 |
|---|---|
| [4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md) | FPGA 原型与 ASIC 硬核实现参考规范 v1.0：现成 FPGA 路线 A/B；54×80 仅作 ASIC/MPW 目标参考（估算数，未综合实测） |
| [4320-CSR-VERIFICATION.md](4320-CSR-VERIFICATION.md) | **验证契约**：DUT 接口/位序、黄金计数、测试项、FPGA 原型与 ASIC 两道门、报告要求 |
| [vectors/README.md](vectors/README.md) | 黄金向量生成/检查说明；已附 `smoke_15b.csv` / `smoke_16b.csv` / `smoke_13b.csv` |
| [reports/README.md](reports/README.md) | 验证报告提交位置与模板；当前为空 |

工具：`tools/fpga_4320_verify.py`（生成全量/烟测向量、检查 DUT CSV、工具自检）。

## 2. 其他智能体的工作流（必须留证据）

1. 阅读 [4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md) 与 [4320-CSR-VERIFICATION.md](4320-CSR-VERIFICATION.md)，选定路线：
   - **FPGA-A**：稀疏 CSR，LUT/FF，0 BRAM；组合预译码 + `err_topo_54`；这是 v1.0 推荐路线。
   - **FPGA-B**：满配 4320，`13b` 索引 + `4096+512` 双 bank BRAM（约 10.5 块 BRAM36K；不开 8192）。
   - **ASIC/MPW-54×80**：仅作为未来硬核目标参考，**不是**现成 FPGA 路线，不能作为 FPGA 验收结果提交。
2. 在独立分支/工作树实现 DUT/RTL（或先做行为级 RTL），**不要改** `isa/isa.py` 的 4320 语义；如发现契约问题，先在报告中举证，不擅自改语义。
3. 生成黄金向量并跑仿真：
   ```bash
   python3 tools/fpga_4320_verify.py selftest
   # 路线 B / ASIC 2b/t 输入按需选择 13b / 15b / 16b：
   python3 tools/fpga_4320_verify.py gen --mode 13b --out /tmp/13b_full.csv
   python3 tools/fpga_4320_verify.py check --mode 13b \
       --expected /tmp/13b_full.csv --dut /tmp/13b_dut.csv
   ```
   - FPGA-A 按 RTL 输入编码选 `15b`/`16b`/`13b` 之一（若 RTL 输入是原生 2b/t 用 15b/16b；若用 13b 索引用 13b）；**至少报告所选编码的全量结果**。
   - FPGA-B 必须跑 **13b 全量 8192**（4320 有效 + 3872 非法），并验证 `4096+512` 双 bank 映射。
   - ASIC-54×80（未来硬核）才使用 `15b/16b` 全量并验证 54×80 双射/译码器参考；不得写成 FPGA 实测。
   - 也可用 `docs/fpga/vectors/smoke_*.csv` 做冒烟；**验收必须全量**（15b 32768 / 16b 65536 / 13b 8192）。
4. 做负面/变异自证（见验证文档 §5）：例如故意用 `addr % 81 == 80` 判冗余、故意改 `row`/`col` 或 `err_topo54`，检查器必须变红；报告里给出失败计数。
5. 做 FPGA 综合/实现：给出工具、器件/板卡、资源、时序/Fmax、功耗（可得时）、日志。**行为模型仿真不等于 FPGA 实测**；上板结果与仿真结果分开写。ASIC/MPW 的晶体管数/综合报告单列，不能冒充 FPGA 结果。
6. 把报告写到 [reports/README.md](reports/README.md) 指定位置，文件名 `YYYY-MM-DD-<agent>-<route>.md`（route：`fpga-a` / `fpga-b` / `asic-54x80`），并附原始日志/向量/脚本路径或摘要。

## 3. 闸门

- **FPGA 原型验证（当前）**：路线 A 或 B 完成全量仿真验收 + 负面控制 + 报告落盘；路线 B 还必须验证 `13b` 8192 全量与 `4096+512` 双 bank；合成/上板声明需 V7/V8。
- **硬核（ASIC/MPW）前置**：先完成至少一条 **FPGA 原型路线** 的验证报告，才进入硬核/ASIC RTL 工作；若目标为 54×80 物理矩阵，另需完成 ASIC 参考验证（15b/16b 54×80 双射、译码器/门级参考，单独报告为 `asic-54x80`）。
- **禁止**：把 Python/VM 结果写成 FPGA 验证；把 54×80 写成“FPGA 可实现”；把 2b/t 物理层 `11`、容器 `243..255`、语义层 54 个 ECC 空洞混写；把行为仿真写成 FPGA 实测。

## 4. 当前状态（2027-01-02）

- 语义层 4320 有效域已实现并提交：`isa/isa.py`、`isa/asm.py`、双 VM、C 编译器对象输入、`tests/csr_4320_e2e.py`（50 PASS）；语义层提交 `5cd0cae`。
- 验证包已提交（`a508340` 起）：参考规范、验证契约、工具、3 份 smoke 向量；**尚无任何 FPGA/RTL 验证报告**。
- 2b/t 硬核、FPGA 原型 RTL/板测、ASIC/MPW 均未实现；本目录是下一步其他智能体真实工作的入口。
