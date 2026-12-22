# 图 2：TF45 浮点数据流（Lower 段补全，W3.8 收官）

状态：**完成（W3.8）**。本页补全 [`m4-skeleton.md`](m4-skeleton.md) 图 2 的 Lower 段：F 指令选择、
舍入、调用约定与常量/静态初值边界；范围是当前三进制目标 `TF45`（1 符号 + 10 阶码 + 34 尾数 =
45 trit，9 tryte），不宣称 IEEE 754 语义。口径：语料内已测。

## 1. 全段数据流

```text
C 源码文本（浮点字面量 / float double long double 类型 / 算术 / 比较 / 转换）
   │
   ▼  ① Lex + 字面量内核（cc/declit.c；host/guest 同一份源码）
   trv_dec_to_tf45：十进制文本 → 纯整数走位（×3 归一化、10^k 分块、34-trit 尾数半升舍入）
   → 45-trit TF45 raw（9 tryte），不经过 binary64 中间值
   （cc/cc.c λ 持有时挂 TRV_FLT_MARK，raw 存 numw）
   │
   ▼  ② Parse / 类型
   float / double / long double → TypeKind TY_FLOAT / TY_DOUBLE / TY_LDOUBLE（均 9 tryte）；
   字面量 / 转换 / 声明初值 / 函数形参与返回值均以 TF45 raw 为运行时载体
   │
   ▼  ③ Sema / Lower（cc.c 旧路径 fsem + eval_*；C 前端 HIR 同用 emit_*）
   · 算术同类型：FADD / FSUB / FMUL / FDIV（emit_farith_v，freg 虚拟号 64..95）
   · 一元负：emit_fneg_raw 翻转 TF45 符号 trit（不用 FSUB(0,a) 以免丢 -0.0）
   · 比较：FEQ / FLT / FLE（emit_fcmp_v）→ 整数 0/1；<=/>= 交换操作数方向
   · 真值：emit_ftruth = (a != +0.0)（FEQ(a,+0.0) 取反；-0.0 正确为假）
   · 整浮转换：emit_fcvt_raw（i2f: FCVT.F；f2i: FCVT.W.T 向零截断）；emit_fcvt_v 按 ITAB
     funct 硬校验方向；转换结果仍落 TPOOL 整数寄存器（raw）
   · 复合赋值 / ++ / --：emit_fincdec 经 FLW→FADD/FSUB ±1.0→FSW 写回 raw
   · 标记/记忆：freg 只在指令瞬间借用；运行时载体始终为整数寄存器里的 TF45 raw
     （freg 虚拟号 64..95 与整数 0..31 严格分离，不入 TPOOL）
   │
   ▼  ④ Emit / VM
   记录流 → TRV2 指令；F 指令物理寄存器 f0..f31；VM `TF45` 有限数 add/mul/div/sqrt/cmp
   走整数尾数精确算法（round-to-nearest half-up；指数差 >44 时加法的精确结果即大数，
   见 docs/TF45-EXACT-ARITH.md）
   │
   ▼  ⑤ 运行时 libc / 外部兼容
   libc-musl/musl/strtod.c 反向 #include "../../cc/declit.c"（同一份字面量内核）；
   ecvt/fcvt/gcvt 的 double 形参在 TriRV ABI 中是 TF45 raw 载体（整数搬运），
   不经过 F 指令；tests/float_libc_e2e.py 锁定 strtod/atof 的任意长度正确舍入
```

## 2. Lower 段补全表（图 2 的缺项）

| 面 | 选择 / 约束 | 代码锚点 | 检测 |
|---|---|---|---|
| F 算术指令 | 仅同类型（或已插整浮转换后）浮点二元 `+ - * /` 发 `FADD/FSUB/FMUL/FDIV`；整数路径不被误改 | `emit_farith_v` / `eval_bin` / `hr_emit_expr` | `cc_float_arith.py`、`cc_float_convert.py`、`matrix/float.c` |
| 舍入 | 字面量：`trv_dec_to_tf45` 精确有理数、半升（`2r >= den`）；VM 算术：整数尾数 round-to-nearest half-up；值域 ±Inf/NaN 保留 | `cc/declit.c`、`float/float.h`、`float/float.py` | `cc_float_parse.py`、`cc_float_threeway.py`、`float_grid.py`、`float_arith_fuzz.py`、`cc_fparse_edge.py` |
| 比较 / 真值 | `< <= > >=` 经 `FEQ/FLT/FLE` 产整数 0/1；`<=/>=` 交换；`&&`/`||`/`!`/条件/三目用 `emit_ftruth` | `emit_fcmp_v`、`emit_ftruth` | `cc_fcmp_emit.py`、`cc_ftruth.py`、`cc_f2bool.py`、`matrix/float.c` |
| 整浮转换 | `i2f` → `FCVT.F`；`f2i` → `FCVT.W.T` 向零截断；混合算术/实参/返回值/三目/声明初值统一 `emit_fcvt_raw` | `emit_fcvt_raw`、`emit_fcvt_v`、`hir_conv_classify`（F1） | `cc_float_convert.py`、`cc_f2i_contract.py`、`cc_b4e_contract.py`、`matrix/float.c` |
| 一元负 / -0.0 | 符号 trit 翻转（`emit_fneg_raw`）；`-0.0` 与 `+0.0` 比较相等、真值均为假 | `emit_fneg_raw`、`emit_ftruth` | `cc_fneg.py`、`cc_float_narrow_threeway.py`、`matrix/float.c` |
| 调用约定 | `float/double/long double` 均占 1 个 9-tryte TF45 raw 字；按标量 ABI 走寄存器窗口/参数块，返回走 a0；**不引入独立 F 寄存器调用约定**；与 `abi/abi.json` 一致 | `eval_call`、`gen_func`、`abi/abi.json` calls | `cc_float_convert.py`、`cc_f2i_contract.py`、`abi_lock.py`、`matrix/float.c`、`trvo_e2e.py`（T9b double 形参） |
| 静态初值 / 常量表达式 | 浮点静态初值按叶子目标类型求值（字面量/±/cast/整数常量 → `tf_raw_from_int`、`tf_int_from_raw`）；不可折叠浮点算术/比较**响亮拒绝**，不静默落整数 | `s_fval`、`s_ival`、`init_encode`、`fsi_*` | `cc_fstatic_init.py`（含 D01–D16 拒绝）、`cc_const_eval.py`、`cc_fcompound.py` |
| 跨目标列 | 宿主 clang 仅用作整数值 oracle 的独立列；目标期望按 TF45 raw / VM 实测；tri-tcc 列按 ADR-17 登记表示层差异 | `tests/_tf45_dec.py`、`tests/cc_float_threeway.py`、`tests/float_grid.py` | 上述套件全绿 + `tests/matrix/float.c` |

**边界（不越组）**：编译期浮点**算术/比较折叠**（`1.0-4.0`、`1.0/3.0`）当前不在 M4 重开，
按 N-M4-1 诊断拒绝（`cc_fstatic_init.py` D01–D16）；该不变量/G-M4-1 已按 2026-12-14 裁决
归属 M3 F1/F4（见 `M4-pending.md` 注记），不在 W3.8 的 14 项 M4 销项内。`_Complex` 是 C99/P5
载体（re/im 对），不是 TF45 的 C23 新特性。

## 3. 三对应与销项锚点

- **图**：本页（图 2 的 Lower 段补全）。
- **不变量**：`docs/INVARIANTS.md` N-M4-1（已转 M3）；本页登记当前已实现数据流的边界。
- **形态矩阵**：`tests/matrix/float.c`（10 形状：5 正例 + 5 边界；宿主 clang/trirv_cc→VM 对拍）；
  穷举套件见本页表。
- **M4-pending 销项**：图 2 的「浮点数据流：Lower 段补全」在 `docs/M4-pending.md` 以本页 +
  `tests/matrix/float.c` + `tests/cc_matrix.py` 为证据。
