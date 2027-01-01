# TriRV 4320 CSR 地址域 —— FPGA/RTL 验证契约 v1.0

状态：**待验证（2027-01-02 建立；暂无验证报告）**
必读：[4320-CSR-REFERENCE.md](4320-CSR-REFERENCE.md)（硬件布局参考）、[README.md](README.md)（工作流/闸门）。黄金语义：`isa/isa.py` 的 `csr_topology_ok()`；自检：`tests/csr_4320_e2e.py`。

## 1. 层级与不变量

- **语义层**：CSR 原始域 `7 trit × 2 bank = 4374` 槽；有效 `4320`；每轴偏移 `720..728` 共 `6×9=54` 个 ECC 拓扑冗余非法。
- **物理层 2b/t**：每 trit 2 bit（`00/01/10` 合法、`11` 非法）；它是硬核/FPGA 契约，不是语义域。
- **容器层 base-243**：`243..255` 非法（ADR-40）；本验证**不建模**容器层。
- 三个非法域独立：语义 `54` / 物理 `11` / 容器 `243..255`。

## 2. DUT 输入位序（必须逐位一致）

2b/t 单 trit：`00=0`、`01=1`、`10=2`、`11=非法`（`b1 b0`）。

| 路线 | 输入 | 位序（MSB→LSB） | 说明 |
|---|---|---|---|
| **15b 直驱（推荐）** | `code15[14:0]` | `bank[14]` + `t6..t0`（每 trit 2 bit） | `bank∈{0,1}`；`addr = bank·2187 + Σ t_i·3^i`；`axis=bank·3+t6`；`rank=t5·243+t4·81+t3·27+t2·9+t1·3+t0` |
| **16b 容器** | `code16[15:0]` | `t7..t0`（每 trit 2 bit） | `t7` 是 bank trit：0/1 有效，2 为未用（`err_unused`），3 为 `phys11`；`addr` 用 `t7·2187 + Σ_{i<7} t_i·3^i` |
| **13b 压缩（可选）** | `code13[12:0]` | dense 二进制 | `dense = axis·720 + rank`（0..4319 有效）；`4320..8191` 未用；`addr = axis·729 + rank` |

**54×80 硬件坐标**：

```
row = ((bank*3 + t6)*3 + t1)*3 + t0     # 0..53
col = ((t5*3 + t4)*3 + t3)*3 + t2       # 0..80
```

有效 `(row,col)` 恰为 `54×80=4320`；`col==80`（`t5=t4=t3=t2=2`）等价于 `addr % 729 >= 720`（54 个 ECC 空洞）。**禁止用 `addr % 81 == 80`**（会撞 `stval=0x143` 等标准 CSR 号）。

## 3. DUT 输出契约

每个输入 code 输出一行（CSV 头）：

```
code_hex,phys11,err_topo54,valid,row,col,err_unused
```

- `code_hex` 可用 `0x` 十六进制；若用十进制可改为 `code_dec`（检查器两者都接受）。
- 布尔列用 `0/1`。
- **优先级**：`phys11`（任一 trit=11）最高；`16b` 的 `t7=2` 为 `err_unused`；`13b` 的 `code>=4320` 为 `err_unused`；其次按语义域判 `valid` / `err_topo54`。
- `valid=1` 时 `row`/`col` 必须精确匹配（15b/16b/13b）；`valid=0` 时 `row`/`col` 可留空或给值，检查器只要求错误标志正确。
- 每个输入 code 必须恰好出现一次；不得缺行/重行/多行。

## 4. 黄金计数（全量）

| 路线 | 输入总数 | valid | err_topo54 | phys11 | err_unused |
|---|---:|---:|---:|---:|---:|
| 15b | 32768 | 4320 | 54 | 28394 | 0 |
| 16b | 65536 | 4320 | 54 | 58975 | 2187 |
| 13b | 8192 | 4320 | 0 | 0 | 3872 |

（15b: 4374 合法三进制 raw = 4320 有效 + 54 空洞，余 28394 含 `11`；16b: 6561 合法 = 4320 + 54 + 2187 `t7=2`，余 58975 含 `11`；13b: 4320 + 3872。）

## 5. 测试项与验收

### 5.1 必须项

| 编号 | 测试 | 判定 |
|---|---|---|
| V1 | 所选路线**全量**向量仿真（15b 32768 / 16b 65536 / 13b 8192） | `tools/fpga_4320_verify.py check ...` 返回 `FPGA_4320_CHECK OK`，缺/多/错 = 0 |
| V2 | 54 个 ECC 空洞普查 | 每轴 `[720..728]` 共 54 个均 `valid=0, err_topo54=1`；`err_unused=0`（15b/16b） |
| V3 | 标准 CSR 0 冲突 | `0x001..0x003`、`0x100..0x18F`、`0x200..0x28F`、`0x300..0x34F`、`0x3A0..0x3EF`、`0x600..0x68F`、`0x700..0x7BF`、`0xB00..0xB1F`、`0xB80..0xB9F`、`0xC00..0xC1F`、`0xC80..0xC9F`、`0xF11..0xF15` 全部 `valid=1`；`stval=0x143` 必须 `valid=1` |
| V4 | 54×80 双射 | 4320 个有效 `(row,col)` 唯一；`col==80` 恰 54 个；与 §2 公式一致 |
| V5 | 物理 `11` | 任一 trit 置 `11` 时 `phys11=1, valid=0, err_topo54=0`；15b/16b 的 11 注入全部覆盖 |
| V6 | 负面控制（能红自证） | 至少一个变异 DUT 使检查器返回失败：如用 `addr%81==80`、错排 `(t5,t4)↔(t1,t0)`、翻转 `err_topo54`/`valid`/`row`；报告失败计数 |
| V7 | 综合/实现报告 | 工具/器件/板卡、资源（LUT/FF/BRAM/DSP）、时序/Fmax、功耗（可得时）；无未解释 latch/严重警告 |
| V8 | 上板（若目标为板级验证） | 实测日志/结果与仿真分开；给出位流/工程/脚本路径 |

### 5.2 硬核前置闸门

- **RTL/ASIC 硬核开始前**：完成 V1–V6，且报告落盘（`docs/fpga/reports/`）；至少一条路线全量通过。
- **声称 FPGA 实测通过**：必须 V7；板级声称必须 V8。
- 不得把行为级 RTL 仿真写成“FPGA 实测”；不得把软件黄金模型当 RTL。

## 6. 黄金向量与检查

```bash
python3 tools/fpga_4320_verify.py selftest
python3 tools/fpga_4320_verify.py gen --mode 15b --out /tmp/15b_full.csv
python3 tools/fpga_4320_verify.py check --mode 15b \
    --expected /tmp/15b_full.csv --dut /tmp/15b_dut.csv
```

`--smoke` 生成少量边界/标准/全部 54 空洞/11 注入样例（已附 `docs/fpga/vectors/smoke_*.csv`）；硬核验收用全量。工具自检会验证三路线计数、15b 语义等价与 `a%81` 负控制。

## 7. 报告要求（写到 `docs/fpga/reports/`）

文件名 `YYYY-MM-DD-<agent>-<mode>.md`；必须包含：

1. 仓库 SHA、分支/工作树、工具版本（Agda/Verilator/Vivado/Quartus 等）、命令原文；
2. 路线（15b/16b/13b）、DUT 源文件/工程路径、生成向量文件 SHA256；
3. V1–V8 逐项 PASS/FAIL 计数与日志摘要（原始日志路径/附件）；
4. 负面控制：变异点、预期失败、实测失败；证明测试不是真空；
5. 复现步骤、偏差/限制、结论（不得写“已验证”而无日志）。

模板见 [reports/README.md](reports/README.md)。报告落盘并经复核后，才可把 [README.md](README.md) §4 的状态从“待验证”更新为对应路线“已验证”。
