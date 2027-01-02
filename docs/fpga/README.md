# TriRV FPGA / RTL 验证工作区（`docs/fpga/`）

状态：**待其他智能体真实验证**（2027-01-02 建立；当前 0 份 FPGA 验证报告，仓库无 RTL/FPGA 实现）
定位：4320 CSR 地址域的 **FPGA 原型验证入口**，也是硬核实现（ASIC/MPW）的**前置工作**。数学与软件计算（`isa/isa.py`、PyVM/CVM、`tests/csr_4320_e2e.py`）只是黄金模型，**不能替代 FPGA 上的真实验证**。

> **2027-01-02 v1.0 更正**：现成 FPGA 的 BRAM 是 `2^k` 硬宏，不能改成 `54×80` 物理矩阵。`54×80` 是 **ASIC/MPW 目标拓扑**，不是 FPGA 路径；FPGA 原型期只走现成商用 FPGA 的路线 A（稀疏 CSR LUT/FF）或路线 B（`13b + 4096+512` 双 bank BRAM）。详见 [4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md) §1–§5。

## 1. 文件

| 文件 | 用途 |
|---|---|
| [4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md) | FPGA 原型与 ASIC 硬核实现参考规范 v1.0：现成 FPGA 路线 A/B；54×80 仅作 ASIC/MPW 目标参考（估算数，未综合实测） |
| [4320-CSR-VERIFICATION.md](4320-CSR-VERIFICATION.md) | **验证契约**：DUT 接口/位序、黄金计数、测试项、FPGA 原型与 ASIC 两道门、报告要求 |
| [BOARD-TANG-MEGA-138K.md](BOARD-TANG-MEGA-138K.md) | 板卡参照：Sipeed Tang Mega 138K Dock 规格与 4320 CSR 的 B-SRAM 映射（340×18Kb；4096+512 或 9×512 均 18 块；base-243 64-bit 与 2b/t 80-bit 分开核算） |
| [EXT-PATENT-CN119652311A-HUAWEI.md](EXT-PATENT-CN119652311A-HUAWEI.md) | 外部参照笔记：华为三进制电路专利 CN119652311A（电压模式 MVL/多阈值/CNTFET；披露与推断分栏；含 Fig.12 1×1 与 2×2 口径、ratioed 功耗/噪声风险、标准 {0,1,2} 对齐与 FTO 提醒；非本仓库实现/非验证契约） |
| [vectors/README.md](vectors/README.md) | 黄金向量生成/检查说明；已附 `smoke_15b.csv` / `smoke_16b.csv` / `smoke_13b.csv` |
| [reports/README.md](reports/README.md) | 验证报告提交位置与模板；当前为空 |

工具：`tools/fpga_4320_verify.py`（生成全量/烟测向量、检查 DUT CSV、工具自检）。

## 2. 其他智能体的工作流（必须留证据）

1. 阅读 [4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md) 与 [4320-CSR-VERIFICATION.md](4320-CSR-VERIFICATION.md)，选定路线：
   - **FPGA-A**：稀疏 CSR，LUT/FF，0 BRAM；组合预译码 + `err_topo_54`；这是 v1.0 推荐路线。
   - **FPGA-B**：满配 4320，`13b` 索引 + B-SRAM（`4096+512` 或 `9×512`，物理深度 4608、含 288 空余；不开 8192）。base-243 64-bit 存法在 Tang Mega 138K 上为 18 块 18Kb B-SRAM（等效 9 块 BRAM36K）；2b/t 80-bit 存法另算。
     - 若目标板为 Tang Mega 138K（340×18Kb B-SRAM）：base-243 64-bit 存法可用 `4096+512` 或 `9×512`（均 18 块 18Kb B-SRAM = 5.29%）；2b/t 80-bit 存法需另算，不能沿用 18 块；详见 [BOARD-TANG-MEGA-138K.md](BOARD-TANG-MEGA-138K.md)。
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
   - FPGA-B 必须跑 **13b 全量 8192**（4320 有效 + 3872 非法），并验证所选 `4096+512` 或 `9×512` 存储映射。
   - ASIC-54×80（未来硬核）才使用 `15b/16b` 全量并验证 54×80 双射/译码器参考；不得写成 FPGA 实测。
   - 也可用 `docs/fpga/vectors/smoke_*.csv` 做冒烟；**验收必须全量**（15b 32768 / 16b 65536 / 13b 8192）。
4. 做负面/变异自证（见验证文档 §5）：例如故意用 `addr % 81 == 80` 判冗余、故意改 `row`/`col` 或 `err_topo54`，检查器必须变红；报告里给出失败计数。
5. 做 FPGA 综合/实现：给出工具、器件/板卡、资源、时序/Fmax、功耗（可得时）、日志。**行为模型仿真不等于 FPGA 实测**；上板结果与仿真结果分开写。ASIC/MPW 的晶体管数/综合报告单列，不能冒充 FPGA 结果。
6. 把报告写到 [reports/README.md](reports/README.md) 指定位置，文件名 `YYYY-MM-DD-<agent>-<route>.md`（route：`fpga-a` / `fpga-b` / `asic-54x80`），并附原始日志/向量/脚本路径或摘要。

## 3. 闸门

- **FPGA 原型验证（当前）**：路线 A 或 B 完成全量仿真验收 + 负面控制 + 报告落盘；路线 B 还必须验证 `13b` 8192 全量与所选 `4096+512` 或 `9×512` 存储映射；合成/上板声明需 V7/V8。
- **硬核（ASIC/MPW）前置**：先完成至少一条 **FPGA 原型路线** 的验证报告，才进入硬核/ASIC RTL 工作；若目标为 54×80 物理矩阵，另需完成 ASIC 参考验证（15b/16b 54×80 双射、译码器/门级参考，单独报告为 `asic-54x80`）。
- **禁止**：把 Python/VM 结果写成 FPGA 验证；把 54×80 写成“FPGA 可实现”；把 2b/t 物理层 `11`、容器 `243..255`、语义层 54 个 ECC 空洞混写；把行为仿真写成 FPGA 实测。

## 4. 当前状态（2027-01-02）

- 语义层 4320 有效域已实现并提交：`isa/isa.py`、`isa/asm.py`、双 VM、C 编译器对象输入、`tests/csr_4320_e2e.py`（53 PASS）；语义层提交 `5cd0cae`。
- 验证包已提交（`a508340` 起）：参考规范、验证契约、工具、3 份 smoke 向量；**尚无任何 FPGA/RTL 验证报告**。
- 2b/t 硬核、FPGA 原型 RTL/板测、ASIC/MPW 均未实现；本目录是下一步其他智能体真实工作的入口。

## 5. 路线纪律：经济与物理边界（2027-01-02 用户分析摘记）

以下为**决策依据/量级估算**，金额与缺陷密度是示意假设（非晶圆厂报价或签核数据），不构成预算承诺：

- **财务摊平**：`Q_BE = NRE总 / 单颗毛利`。以示意 NRE `$2M/$10M/$30M/$100M` 与单颗毛利 `$20–$250` 估算，回本销量在数万至数百万片量级；通用新架构在无成熟软件栈时很难自然达到。
- **物理单价**：`2b/t` 的线效率是 `log₂3/2 = 79.25%`，相对二进制多约 `26.2%` 线宽；纯三进制 `3-trit LUT` 配置位虽可从 `2×LUT6=128b` 降到 `27×2=54b`（省 57.8%），但 **可编程布线/开关矩阵仍按 2b/t 消耗 6 线/3 trit**，省下的 LUT 配置位救不了布线膨胀。若面积因线宽 +26.2%，按示意泊松良率模型等效单颗硅成本会再涨约 30%–46%。
- **拐点**：只有原生单线三态器件（MVL：多阈值 CMOS/CNTFET/RRAM/FeFET 等）才能把单位熵线轨压掉 `1−1/log₂3 = 36.9%`，从物理上翻盘。

**据此的路线纪律**：

1. **当前只做现成商用 FPGA 上的原型验证（路线 A/B）**，把 TriRV/GF(3) 算子核的 LUT/功耗/BRAM 实测数据拿出来；这是硬核实现前的最小现金代价验证。
2. **不立项“2b/t 通用三进制 FPGA”**（含定制 FPGA/改 BRAM 硬宏）；它既无财务回本优势，也无物理单价优势。
3. **第一颗自研硅片优先做领域专用硬核 ASIC**（TriRV/GF(3) 加速器/专用处理器；需要局部可编程可嵌小块 eFPGA），而不是通用 FPGA；54×80 仅作为未来 ASIC/MPW 目标参考。
4. **通用“三进制 FPGA”大额押注只留给原生 MVL 器件路线**；在单线三态开关/存储测试片跑通前，不把该目标排入当前主线。

外部参照：华为三进制电路专利 CN119652311A（电压模式 MVL、多阈值 MOS/IGBT/CNTFET、算术/近似乘法 IP，不是 2b/t 通用 FPGA）的阅读笔记见 [EXT-PATENT-CN119652311A-HUAWEI.md](EXT-PATENT-CN119652311A-HUAWEI.md)。

**IP/专利底线**：MVL 晶体管门电路目前没有通用开源专利池；CC BY 4.0 等开源 ISA/硬件许可不豁免第三方电路专利；RISC-V 开源只解放 ISA 层，TriRV 是受 RISC-V 启发的自定义三进制 ISA（非认证兼容核）。可借鉴的公有路线、FTO 动作与 ISA/物理层解耦策略见专利笔记 §7。
