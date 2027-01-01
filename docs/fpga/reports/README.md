# FPGA 验证报告提交区

当前报告数：**0**（2027-01-02）。

其他智能体完成真实验证后，按 `YYYY-MM-DD-<agent>-<route>.md` 新建报告（route = `fpga-a` / `fpga-b` / `asic-54x80`）。不要把报告写成“已通过”而缺日志；未落盘报告前，[../README.md](../README.md) 的状态保持“待验证”。**现成 FPGA 只能是 `fpga-a` 或 `fpga-b`；`asic-54x80` 是 ASIC/MPW 参考，不能写成 FPGA 实测。**

## 报告模板

```markdown
# 4320 CSR 验证报告 — <fpga-a/fpga-b/asic-54x80> — <日期> — <agent>

## 0. 结论
- 路线：FPGA-A / FPGA-B / ASIC-54x80
- 输入编码：15b / 16b / 13b
- 层次：行为级 RTL 仿真 / 综合后仿真 / FPGA 上板 / ASIC 参考（分别列）
- 结论：PASS / FAIL（逐项列出 V1–V8）

## 1. 环境与版本
- 仓库 SHA / 分支 / 工作树：
- 工具与版本（Verilator/Vivado/Quartus/仿真器/板卡）：
- 器件/板卡：

## 2. DUT 与向量
- DUT 源文件/工程路径：
- 向量生成命令 + 文件 SHA256：
- 位序实现与 4320-CSR-VERIFICATION §2 的对照：
- 若路线 B：`4096+512` 双 bank 映射与实际 BRAM 块数：

## 3. 全量结果（V1）
- 命令：
- `FPGA_4320_CHECK OK` 日志/退出码：
- 计数 expected/dut/missing/extra/mismatch：

## 4. V1a/V1b/V1c 与 V2–V8 逐项
- V1a FPGA-A 全量 / V1b FPGA-B 13b 全量 / V1c ASIC 54×80 参考（按路线填）：
- V2 54 空洞：
- V3 标准 CSR 0 冲突：
- V4 54×80 双射：
- V5 11 非法：
- V6 负面控制（变异点 → 必须 FAIL，实测失败计数）：
- V7 综合/时序/资源：
- V8 上板（若有）：

## 5. 日志与附件
- 原始日志路径/摘要：
- 工程/脚本/位流路径：

## 6. 偏差、限制与复核
- 与参考规范的偏差：
- 未覆盖项：
- 复核人/复核结论：
```
