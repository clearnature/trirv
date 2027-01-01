# FPGA 4320 CSR 黄金向量

- 生成器：`tools/fpga_4320_verify.py`。
- 路线对应：**FPGA-A** 按 RTL 输入选 `15b/16b/13b` 之一；**FPGA-B 必须用 `13b`**；**ASIC-54×80** 参考用 `15b/16b`（不是现成 FPGA 路径）。
- 已提交 **smoke** 向量（少量边界/标准 CSR/全部 54 空洞/11 注入）：
  - `smoke_15b.csv`（88 行数据 + 表头）
  - `smoke_16b.csv`（92 行数据 + 表头）
  - `smoke_13b.csv`（70 行数据 + 表头）
- 序列：`code_hex,code_dec,phys11,err_topo54,valid,row,col,err_unused,addr,axis,rank,dense13`；
  DUT 输出至少提供 `code_hex`（或 `code_dec`）与 `phys11,err_topo54,valid,row,col,err_unused`。
- 硬核前置验收用**全量**（不要只用 smoke）：
  ```bash
  python3 tools/fpga_4320_verify.py gen --mode 15b --out /tmp/15b_full.csv
  # 仿真后得到 /tmp/15b_dut.csv，再：
  python3 tools/fpga_4320_verify.py check --mode 15b \
      --expected /tmp/15b_full.csv --dut /tmp/15b_dut.csv
  ```
  16b 用 `--mode 16b`（65536 行），13b 用 `--mode 13b`（8192 行）。
- 位序/计数/验收见 [../4320-CSR-VERIFICATION.md](../4320-CSR-VERIFICATION.md)。全量文件不提交仓库（按需生成）；smoke 文件随文档提交。
