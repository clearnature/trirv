# TriRV 4320 CSR 地址域 —— FPGA 原型与 ASIC 参考验证契约 v1.0

状态：**待验证（2027-01-02 建立；2027-01-02 修订为 FPGA 路线 A/B + ASIC 54×80 参考两道门）**
必读：[4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md)（FPGA 原型与 ASIC 参考规范）、[README.md](README.md)（工作流/闸门）。黄金语义：`isa/isa.py` 的 `csr_topology_ok()`；自检：`tests/csr_4320_e2e.py`（53 PASS）。
**先定路线**：现成 FPGA 不能把 BRAM 改成 54×80 硬宏；FPGA 原型只走路线 A/B，54×80 是 ASIC/MPW 目标，单列为 `asic-54x80` 报告，**不能**写成 FPGA 实测。

## 1. 层级与不变量

- **语义层**：CSR 原始域 `7 trit × 2 bank = 4374` 槽；有效 `4320`；每轴偏移 `720..728` 共 `6×9=54` 个 ECC 拓扑冗余非法。
- **物理层 2b/t**：每 trit 2 bit（`00/01/10` 合法、`11` 非法）；是硬核/FPGA 输入编码契约，不是语义域。
- **容器层 base-243**：`243..255` 非法（ADR-40）；本验证不建模容器层。
- 三个非法域独立：语义 `54` / 物理 `11` / 容器 `243..255`。

## 2. 路线与输入编码（必须逐位一致）

| 路线 | 层次 | 输入编码 | 说明 |
|---|---|---|---|
| **FPGA-A** | 现成 FPGA | 15b / 16b / 13b（按 RTL 输入选一） | 稀疏 CSR，LUT/FF，0 BRAM；组合预译码 + `err_topo_54`；不是物理 54×80 阵列 |
| **FPGA-B** | 现成 FPGA | **13b** | `dense` 索引进 B-SRAM：`4096+512` 或 `9×512`；存储编码可选 base-243 64-bit 或 2b/t 80-bit，必须声明并分别核算；`4320..8191` 非法 |
| **ASIC-54×80** | ASIC/MPW 硬核参考 | **15b / 16b** | 54×80 物理矩阵参考；当前无 RTL/综合，不得作为 FPGA 验收项 |

2b/t 单 trit：`00=0`、`01=1`、`10=2`、`11=非法`（`b1 b0`）。

| 编码 | 位序（MSB→LSB） | 说明 |
|---|---|---|
| **15b 直驱** | `code15[14:0] = bank[14] + t6..t0`（每 trit 2 bit） | `addr = bank·2187 + Σ t_i·3^i`；`axis=bank·3+t6`；`rank=t5·243+t4·81+t3·27+t2·9+t1·3+t0` |
| **16b 容器** | `code16[15:0] = t7..t0`（每 trit 2 bit） | `t7` 是 bank trit：0/1 有效，2 未用（`err_unused`），3 `phys11`；`addr=t7·2187+Σ_{i<7} t_i·3^i` |
| **13b 压缩** | `code13[12:0] = dense` | `dense=axis·720+rank`（0..4319 有效）；`4320..8191` 未用；`addr=axis·729+rank` |

**54×80 硬件坐标（ASIC 参考；FPGA-A 可复用组合逻辑编号）**：
```
row = ((bank*3 + t6)*3 + t1)*3 + t0     # 0..53
col = ((t5*3 + t4)*3 + t3)*3 + t2       # 0..80
```
有效 `(row,col)` 恰为 `54×80=4320`；`col==80` ⟺ `addr%729>=720`（54 个 ECC 空洞）。**禁止用 `addr%81==80`**（会撞 `stval=0x143` 等标准 CSR）。

**路线 B 映射（必须另测，基存储编码需声明）**：
- **base-243 64-bit/项**（40 trit = 8 tryte×8 bit）：在 Tang Mega 138K（340×18Kb B-SRAM）上，`4096+512`（16+2）或 `9×512`（9×2，512×36 模式）均占 18 块 18Kb B-SRAM（5.29%；等效 9 块 BRAM36K）；9-bit 位宽下 8 tryte 为 72 bit（64 数据 + 8 余量）。`9×512` 无深度级联但仍有 9:1 bank 选择 mux，需报告时序。
- **2b/t 80-bit/项**：4320×80=345,600 bit，需按 B-SRAM 位宽/深度模式另行映射，**不得沿用 18 块**；报告须给出实际块数与配置模式。
- dense 语义：`0..4095` 全有效；`4096..4319` 224 个有效；`4320..8191`（3872 个）非法。若选 `9×512`，bank 划分/地址高位映射须在报告中给出，并与 13b 全量检查交叉核对。
- 报告须给出实际存储编码、bank 映射、每 bank 深度/位宽、B-SRAM/BRAM36K 实际块数、时序/Fmax；以综合报告为准。

## 3. DUT 输出契约

每个输入 code 输出一行 CSV：
```
code_hex,phys11,err_topo54,valid,row,col,err_unused
```
- `code_hex` 可用 `0x` 十六进制；或十进制 `code_dec`（检查器两者都接受）。
- 布尔列用 `0/1`。
- 优先级：`phys11` 最高；16b 的 `t7=2` 为 `err_unused`；13b 的 `code>=4320` 为 `err_unused`；其次按语义域判 `valid` / `err_topo54`。
- `valid=1` 时 `row`/`col` 必须精确匹配（15b/16b/13b）；`valid=0` 时 `row`/`col` 可留空，检查器只要求错误标志正确。
- 每个输入 code 必须恰好出现一次；不得缺行/重行/多行。

## 4. 黄金计数（全量）

| 编码 | 输入总数 | valid | err_topo54 | phys11 | err_unused |
|---|---:|---:|---:|---:|---:|
| 15b | 32768 | 4320 | 54 | 28394 | 0 |
| 16b | 65536 | 4320 | 54 | 58975 | 2187 |
| 13b | 8192 | 4320 | 0 | 0 | 3872 |

（15b: 4374 合法三进制 raw = 4320 有效 + 54 空洞，余 28394 含 `11`；16b: 6561 合法 = 4320 + 54 + 2187 `t7=2`，余 58975 含 `11`；13b: 4320 + 3872。）

## 5. 测试项与验收

| 编号 | 测试 | 判定 |
|---|---|---|
| V1a | **FPGA-A**：按 RTL 输入编码（15b/16b/13b）跑**全量** | `tools/fpga_4320_verify.py check ...` 返回 `FPGA_4320_CHECK OK`，缺/多/错 = 0 |
| V1b | **FPGA-B**：13b 全量 8192 + 存储映射 | 13b 全量 `OK`；bank 映射有效/非法计数一致（`0..4095` 全有效、`4096..4319` 224 有效、`4320..8191` 3872 非法）；报告确认存储编码（base-243 64-bit 或 2b/t 80-bit）与 B-SRAM 块数/映射（Tang Mega 138K base-243 64-bit 为 18 块；不使用 8192 深度） |
| V1c | **ASIC-54×80 参考**（若进入硬核）：15b/16b 全量 + 54×80 双射 | 仅当 `asic-54x80` 报告；不得写成 FPGA 实测 |
| V2 | 54 个 ECC 空洞普查 | 每轴 `[720..728]` 共 54 个均 `valid=0, err_topo54=1`；15b/16b 的 `err_unused=0` |
| V3 | 标准 CSR 0 冲突 | `0x001..0x003`、`0x100..0x18F`、`0x200..0x28F`、`0x300..0x34F`、`0x3A0..0x3EF`、`0x600..0x68F`、`0x700..0x7BF`、`0xB00..0xB1F`、`0xB80..0xB9F`、`0xC00..0xC1F`、`0xC80..0xC9F`、`0xF11..0xF15` 全部 `valid=1`；`stval=0x143` 必须 `valid=1` |
| V4 | 54×80 双射（ASIC 必测；FPGA-A 组合逻辑可复用） | 4320 有效 `(row,col)` 唯一；`col==80` 恰 54 个；与 §2 公式一致 |
| V5 | 物理 `11`（仅 15b/16b 输入路线） | 任一 trit=11 时 `phys11=1, valid=0, err_topo54=0`；注入覆盖每个 trit 位置 |
| V6 | 负面控制（能红自证） | 至少一个变异 DUT 使检查器失败：`addr%81==80`、错排 `(t5,t4)↔(t1,t0)`、翻转 `err_topo54`/`valid`/`row`；报告失败计数 |
| V7 | FPGA 综合/实现报告 | 工具/器件/板卡、LUT/FF/BRAM/DSP、时序/Fmax、功耗（可得时）；无未解释 latch/严重警告；路线 B 必须报实际 BRAM 块数 |
| V8 | FPGA 上板（若目标为板级验证） | 实测日志/位流/工程/脚本路径与仿真分开 |

### 5.1 两道闸门

- **G-FPGA（当前阶段）**：路线 A 或 B 完成 V1a/V1b（按路线）+ V2/V3/V6 + V7（+ V8 若上板），报告落盘 → 这是**硬核实现（ASIC/MPW）的前置**。
- **G-ASIC（未来硬核）**：在 G-FPGA 通过后，另完成 V1c/V4 + ASIC 综合/时序/物理设计报告（`asic-54x80`），才可声称 54×80 物理矩阵/硬核原型验证；FPGA 结果不能替代该门。
- 不得把行为级 RTL 仿真写成“FPGA 实测”；不得把软件黄金模型当 RTL；不得在 FPGA 上声称 54×80 物理矩阵。

## 6. 黄金向量与检查

```bash
python3 tools/fpga_4320_verify.py selftest
# FPGA-B（13b 全量）：
python3 tools/fpga_4320_verify.py gen --mode 13b --out /tmp/13b_full.csv
python3 tools/fpga_4320_verify.py check --mode 13b \
    --expected /tmp/13b_full.csv --dut /tmp/13b_dut.csv
# ASIC-54×80 或 2b/t 输入 FPGA-A（15b/16b 全量）：
python3 tools/fpga_4320_verify.py gen --mode 15b --out /tmp/15b_full.csv
python3 tools/fpga_4320_verify.py check --mode 15b \
    --expected /tmp/15b_full.csv --dut /tmp/15b_dut.csv
```
`--smoke` 生成少量边界/标准/全部 54 空洞/11 注入样例（已附 `docs/fpga/vectors/smoke_*.csv`）；验收用全量。工具自检验证三路线计数、15b 语义等价与 `a%81` 负控制。

## 7. 报告要求（写到 `docs/fpga/reports/`）

文件名 `YYYY-MM-DD-<agent>-<route>.md`（route：`fpga-a` / `fpga-b` / `asic-54x80`）。必须包含：

1. 路线（FPGA-A/FPGA-B/ASIC-54×80）、层次（行为仿真/综合后仿真/FPGA 上板/ASIC 参考）、结论 PASS/FAIL；
2. 仓库 SHA、分支/工作树、工具版本、命令原文；
3. 输入编码（15b/16b/13b）、DUT 源文件/工程路径、向量文件 SHA256；
4. V1a/V1b/V1c/V2–V8 逐项 PASS/FAIL 计数与日志摘要（原始日志路径/附件）；
5. 负面控制：变异点、预期失败、实测失败；
6. 路线 B 的双 bank 映射/BRAM 实际块数；ASIC 参考的 54×80 双射/综合数据（若适用）；
7. 复现步骤、偏差/限制、复核结论（不得写“已验证”而无日志）。

模板见 [reports/README.md](reports/README.md)。报告落盘并经复核后，才可把 [README.md](README.md) §4 的状态从“待验证”更新为对应路线“已验证”；54×80 物理矩阵只能在 `asic-54x80` 报告中标记，不得标记为 FPGA 路线通过。
