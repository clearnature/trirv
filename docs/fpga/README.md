# TriRV FPGA / RTL 验证工作区（`docs/fpga/`）

状态：**待其他智能体真实验证**（2027-01-02 建立；当前 0 份 FPGA 验证报告，仓库无 RTL/FPGA 实现）
定位：4320 CSR 地址域的 **FPGA/RTL 真实验证入口**，也是硬核实现（RTL/ASIC）的**前置工作**。我们这里的数学与软件计算（`isa/isa.py`、PyVM/CVM、`tests/csr_4320_e2e.py`）只是黄金模型；**不能替代 FPGA 上的真实验证**。

## 1. 文件

| 文件 | 用途 |
|---|---|
| [4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md) | 硬件布局参考规范：三层契约、54×80 矩阵、2b/t 译码参考、FPGA 路线（估算数，未综合实测） |
| [4320-CSR-VERIFICATION.md](4320-CSR-VERIFICATION.md) | **验证契约**：DUT 接口、位序、黄金输出、测试项、验收闸门、报告要求 |
| [vectors/README.md](vectors/README.md) | 黄金向量生成/检查说明；已附 `smoke_15b.csv` / `smoke_16b.csv` / `smoke_13b.csv` |
| [reports/README.md](reports/README.md) | 验证报告提交位置与模板；当前为空 |

工具：`tools/fpga_4320_verify.py`（生成全量/烟测向量、检查 DUT CSV、工具自检）。

## 2. 其他智能体的工作流（必须留证据）

1. 阅读 [4320-CSR-VERIFICATION.md](4320-CSR-VERIFICATION.md)，选定物理路线：**15b 直驱**（推荐，54×80 矩阵）/ **16b 8×2b/t** / **13b 二进制压缩**；路线之间不可混用。
2. 在独立分支/工作树实现 DUT/RTL（或先做行为级 RTL），**不要改** `isa/isa.py` 的 4320 语义；如发现契约问题，先在报告中举证，不擅自改语义。
3. 生成黄金向量并跑仿真：
   ```bash
   python3 tools/fpga_4320_verify.py selftest
   python3 tools/fpga_4320_verify.py gen --mode 15b --out /tmp/15b_full.csv
   # DUT 输出 /tmp/15b_dut.csv 后：
   python3 tools/fpga_4320_verify.py check --mode 15b \
       --expected /tmp/15b_full.csv --dut /tmp/15b_dut.csv
   ```
   也可使用 `docs/fpga/vectors/smoke_*.csv` 做冒烟；**硬核前置验收必须至少跑全量**（15b 32768 行 / 16b 65536 行 / 13b 8192 行）。
4. 做负面/变异自证（见验证文档 §5）：例如故意用 `addr % 81 == 80` 判冗余、故意改 `row`/`col` 或 `err_topo54`，检查器必须变红；报告里给出失败计数。
5. 做综合/实现：给出工具、器件/板卡、资源、时序/Fmax、功耗（可得时）、日志。**行为模型仿真不等于 FPGA 实测**；上板结果与仿真结果分开写。
6. 把报告写到 [reports/README.md](reports/README.md) 指定位置，文件名 `YYYY-MM-DD-<agent>-<mode>.md`，并附原始日志/向量/脚本路径或摘要。

## 3. 硬核前置闸门

- **硬核 RTL/ASIC 实现开始前**：至少一条路线完成**全量仿真验收 + 负面控制 + 报告落盘**，且 DUT 输出与 `tools/fpga_4320_verify.py` 黄金模型一致（`FPGA_4320_CHECK OK`）。
- **声称 FPGA 实测通过**：必须有综合/布局布线报告；若声称上板，还需板卡实测日志/资源/时序数据。
- **禁止**：把 Python/VM 结果写成 FPGA 验证；把 2b/t 物理层 `11`、容器 `243..255`、语义层 54 个 ECC 空洞混写；宣称已实现当前尚未实现的 RTL。

## 4. 当前状态（2027-01-02）

- 语义层 4320 有效域已实现并提交：`isa/isa.py`、`isa/asm.py`、双 VM、C 编译器对象输入、`tests/csr_4320_e2e.py`（48 PASS）；提交 `5cd0cae`（语义层）。
- FPGA 验证包：参考规范、验证契约、工具、3 份 smoke 向量已就绪；**尚无任何 FPGA/RTL 验证报告**。
- 2b/t 硬核、FPGA 实现、RTL 均未实现；本目录是下一步其他智能体真实工作的入口。
