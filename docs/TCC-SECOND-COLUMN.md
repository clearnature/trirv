# L1′ 第二列：tri-tcc 构建 tricpp（编译可达，语义阻塞）

> 2026-11-30。目标：`cpp/c/*.c` + guest 运行库 → tri-tcc → TRV，
> 在 VM 上跑 46 语料，作为 trirv_cc 主路线之外的第二编译器对照。
> 结论：**编译链路已打通，但产物语义不可用**；第二列不能作为差分列，
> 需 tri-tcc 后端专项（varargs + 45-trit 整数模型）。主路线不受影响。

## 1. 已打通的链路

- tri-tcc 仓（branch `trirv`）提交 `553b9d26`，修三处后端/链接缺口：
  1. `tri_addr_base`：支持 `VT_LLOCAL`（栈槽存目标指针，先 LW 取指针）；
     `VT_LOCAL/LLOCAL` 大偏移（>±1093）→ imm 物化 + ADD 基址。
  2. 函数序/跋：序言预留 20 槽；大帧 `d>1093` 物化 d 后 `SUB sp/ADD s0`，
     ra/s0 按物化地址落栈；小帧仍走原 5 指令序列。
  3. `tri-link`：补丁快照索引若仍 UNDEF，按名优先找“已定义”符号；
     修复 static 前向声明函数被误报 unresolved
     （最小复现：`static void foo(); int main(){foo();} static void foo(){}`）。
- trirv 仓适配层：
  - `cpp/c/port_tcc/`：`stdio.h`（先含 `<stdarg.h>` 再包 port 头）、
    stdlib/string/ctype/stddef/stdint/unistd/signal/sys/wait 包装、
    `syscall_shim.c`（`__tri_syscall` → openat/close/lseek/read/write/
    write8/brk/exit，syscall 号与 trirv_cc 一致）。
  - 构建宏：`-DNULL=0 -Dsize_t=unsigned -Dbool=int -Dtrue=1 -Dfalse=0
    -D__TRIRV__=1`（对齐 trirv_cc 预定义宏）。
  - 源码可移植性拆分（语义不变）：两处 >8 实参调用拆为 ≤8
    （`cpp_sema_dump.c` 16 参 printf、`cpp_lower_vtbl.c` 9 参 lo_printf）。
- 构建命令（`tools/selfhost_tcc_column.py` 复现）：

```
tinycc/trirv-tcc -nostdlib -DNULL=0 -Dsize_t=unsigned -Dbool=int \
  -Dtrue=1 -Dfalse=0 -D__TRIRV__=1 \
  -I cpp/c/port_tcc -I cpp/c -I tinycc/include \
  cpp/c/*.c cpp/c/port/tri_port_rt.c cc/trirv_libc.c cc/trirv_musl.c \
  cpp/c/port_tcc/syscall_shim.c -o tmp/tcc_column/tricpp_tcc.trv
```

实测：**BUILD OK，222,543 B / 51,417 指令**（trirv_cc 列：281,038 B /
62,459 指令）。

## 2. 阻塞证据（语义）

VM 运行 tri-tcc 版 tricpp：

| 检查 | 结果 |
|---|---|
| `--version` | 输出 `tricpp `（版本串为空；期望 `tricpp 0.1.9`） |
| `selftest-types` | `types 自检：37202056875917938512 PASS / 240747755259375 FAIL`（计数乱码） |
| `selftest-units` | 多项 `FAIL : got=[] want=[int *]`；`units: 20496873982286497248 PASS / ...` |
| L2 样例 3 例 | `test01_counter / test02_vector / test03_inherit` 产物 **0 B**，0/3 恒等 |

主路线对照（同一源码，trirv_cc 构建）：L2 **46 正例字节恒等 / 28 反例
类码一致 / 0 FAIL**；cpp e2e 153/153；lower 46/0/28 全绿——源码拆分未
改变主路线输出。

## 3. 根因

1. **varargs 仍是 spike 桩**：`tinycc/tri-gen.c` 的 `gen_va_start` 直接
   `tcc_error("TriRV spike: varargs")`；而 guest 运行库的 `printf/
   snprintf/vsnprintf` 依赖 `va_list`/`va_arg`。tri-tcc 的 `stdarg.h`
   按 8 字节/寄存器槽假设实现，与 TriRV 9-tryte 字/45-trit 值不匹配，
   变参读出乱码（版本串空、计数巨大）。
2. **C 数据模型不同**：tri-tcc 目标 `PTR_SIZE=9`（45-trit 指针），但
   `LONG_SIZE=4`（32 位 int/long）、`LLONG_SIZE=8`（64 位 long long）；
   trirv_cc 的 int/long/long long 均为 45-trit 容器。cpp 前端用
   `long long` 承载字面量（可达 3^45），tri-tcc 列会在 >2^63 时截断；
   `sizeof(int)=4` 也让依赖 45-trit 宽度的代码路径不可比。
3. **残余 spike 面**：`gfunc_prolog` 对 struct 形参/栈形参仍
   `tcc_error`；本次 tricpp 未触发（全指针/≤8 实参），但属于第二列
   未来会撞到的边界。

## 4. 结论与建议

- **L1′ 第二列当前不可作为差分验收**：能编译 ≠ 语义等价；不得用
  编译成功宣称第二列完成。
- 若要真正建立第二列，需要 tri-tcc 后端专项（按依赖顺序）：
  1. 实现 TriRV 9-tryte varargs（va_start/va_arg 按 9-tryte 字推进）；
  2. 统一整数模型（int/long 至少 45-trit，或明确 32 位模型并让
     cpp 前端避免依赖宽度/大整数字面量）；
  3. 补 struct 按值传参/栈形参（如 cpp 语料需要）。
- 主路线（trirv_cc）不受影响；L1/L2/L3 hermetic 均绿。第二列在
  上述后端工作完成前维持“编译可达、语义阻塞”，不再投入表面适配。

复现：`python3 tools/selfhost_tcc_column.py`（报告模式，不阻断门禁）。
