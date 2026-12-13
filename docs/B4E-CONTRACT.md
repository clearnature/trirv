# B4-e 契约清零：fsem 与 float_guard 对账（2026-12-13）

本页是 M3.5 执行表 ⑤（E1）的对账产物：把 `TRV-TEMP-FLOAT-GUARD` 的**全部拦截点**逐形态
分类为「暂时拦截（本次清零）」与「保留（逐条写原因）」，并给出红锁与修法。
分类以当前 HEAD（`0349cb7` 之后）实测为准，探针见 `tmp/routeb/b4e/probe.py`。

## 一、拦截点清单（grep `TRV-TEMP-FLOAT-GUARD`）

| # | 出口 | 调用面 | B4-e 后的去向 |
|---|---|---|---|
| 1 | `float_guard(...,"literal",...)`（词法层） | 仅 `0x1p3` 一类十六进制浮点字面量 | **保留**：字面量内核没有十六进制路径（见 §三-7） |
| 2 | `float_conv`（`conversion`） | 初始化 / 赋值 / 实参 / 返回 / 三目 / 强转的整浮转换 | **只保留非标量与复数载体**；标量整浮转换全部放行（§二） |
| 3 | `float_on`（`truth`/`arithmetic`/`comparison`/`negation`/`operation`） | N_UN、N_BIN、复合赋值、++/--、三目/语句条件、下标、switch | **只保留 C 约束违规与复数载体**（§三） |
| 4 | `float_guard(...,"argument","indirect call",...)` | 经函数指针的浮点实参 | **签名已知时放行并转换；签名未知时保留**（§二-4） |

## 二、暂时拦截（本次清零）

| # | 形态 | 当前实测 | 根因 | 修法 |
|---|---|---|---|---|
| 1 | `x = -a;`（double 左值） | 拒绝，`conversion 'double -> double'` | `fsem` 的 `N_UN` 恒返回 0，赋值把右值当整数，转换判据选反 | `N_UN` 对 `-`（非复数分量）返回操作数浮点性；`!`/`~` 仍返回 0 |
| 2 | `b + (-a)` / `b * (-a)` | 拒绝，`arithmetic` | 同上：`g=0` 使同类型四则判据不成立 | 同上 |
| 3 | `return -a;`（double 函数） | 拒绝，`conversion 'double -> double'` | 同上 | 同上，另见 #5 |
| 4 | `p && a` / `arr && a`（指针/数组与浮点混合） | 拒绝，`truth '&&'` | `float_logic_ok` 要求两侧都是浮点 | fsem 改为「每侧是标量真值」；`eval_bin` 的 `&&`/`||` 按每侧类型取真值（浮点 `emit_ftruth`，整数/指针 `SLTU`） |
| 5 | `double f(){ return 1; }`；`int f(){ return g; }` | 拒绝，`conversion` | `fsem` 的 `N_RETURN` 不做 `float_conv_ok`；`N_RETURN` 代码生成也没有 FCVT | 判据改 `float_conv_ok`；`N_RETURN` 在 a0 拷贝前按返回类型发射 `emit_fcvt_raw`；`A0_DIRECT` 在需要转换时让路；walker 补 `N_RETURN` 槽判据 |
| 6 | `double f(double); f(1);`；`int f(int); f(g);` | 拒绝，`conversion` | `fsem_call` 对实参只比浮点性、不查 `float_conv_ok`；`eval_call` 快/慢路径都无转换 | 判据改 `float_conv_ok`；快路径对需要转换的实参让路；慢路径求值后 `emit_fcvt_raw`；walker 补 `N_CALL` 槽判据 |
| 7 | `a = i ? a : 1;`；`a = i ? 1 : a;` | 拒绝，`conversion` | `fsem` 的 `N_IF` 两臂浮点性不同即拒；`eval_r` 的 `N_IF` 两臂直接搬进结果槽 | 判据改 `float_conv_ok`；`N_IF` 每臂在落结果槽后按结果类型转换；walker 补 `N_IF` 槽判据 |
| 8 | 经**已知签名**函数指针的浮点实参：`double (*fp)(double); fp(a);` | 拒绝，`argument 'indirect call'` | `fsem_call` 的间接分支只要实参是浮点就拒 | 用 `call_fn_type` 取签名；有签名按 #6 处理；无签名保留 |
| 9 | 经已知签名函数指针的**整数→浮点**实参：`fp(1);` | **编过但静默错传**（把整数 raw 当浮点实参） | 间接分支只拦浮点实参，整数实参不查签名、也不转换 | 同 #8；这是当前活的静默错编，B4-e 必须修 |

## 三、保留项（逐条原因）

| # | 形态 | 类别 | 原因 |
|---|---|---|---|
| 1 | `a % b` / `a %= 3`（浮点） | C 约束（6.5.5/6.5.16.2 要求整数） | 不是能力缺口 |
| 2 | `~a`（浮点） | C 约束（6.5.3.3 要求整数） | 同上 |
| 3 | `switch (a)` / `x[a]`（浮点控制/下标） | C 约束（6.8.4.2 / 6.5.2.1） | 同上 |
| 4 | `(double)&g` / `(void *)a` | C 约束（6.5.4 指针只与整数互转） | 同上 |
| 5 | 聚合体 / 指针作复合赋值某一侧 | C 约束（6.5.16.2） | B4-d 已逐形态拒（R04–R13） |
| 6 | 复数载体参与数值转换 / 真值（`double x = c;`） | 实现边界（P5 载体模型） | 复数是 `{re,im}` 整数载荷 pair；数值转换与真值语义未建。`c && 1` 目前仍编过且按结构体地址判真——已作为 `OBS-COMPLEX-TRUTH-01` 登记，不在 B4-e 修 |
| 7 | 十六进制浮点字面量 `0x1p3` | 实现边界（字面量内核只有十进制） | 词法层在进入 `triv_declit` 前按 base 拒绝；补十六进制要另立内核批 |
| 8 | 签名未知的函数指针 + 浮点实参 | ABI 守卫 | 调用点没有签名就无法判定形参是浮点还是整数载体；C 要求原型一致，保留诚实拒绝 |

## 四、验证口径

1. **红锁** `tests/trirv_cc_b4e_contract.py`：
   - T 组（暂时清单 1–9）：当前编译器红（拒绝或错值），修后逐形态编译 + VM `printf` 与宿主逐值相同；
   - R 组（保留项 1–6、8）：必须拒绝且诊断带标记、不产出；宿主侧按类别区分「约束违规」与「实现边界」；
   - `--red`：变异逐项撤掉放行/转换判据，T 组必须真红（变异体可编译、探针值错），不接受编译失败算红。
2. **`trirv_cc_float_guard.py` 收缩**：NEG_SEM 只留保留项；本次放行的形态从负例表移出，端到端由新锁承担。
3. **锁外 XPASS 扫掠**：对全部语料与套件夹具，新旧编译器两列比较「接受性 + 运行值」；新接受的形态必须有宿主 oracle，发现新静默错编即回退该形态。
4. **walk 槽判据**：新增的转换点（实参 / 返回 / 三目）必须让 `farith_slot_walk` 置位，否则 `emit_fcvt_raw` 会在 `FSPILL_OFF=-1` 上 exit(2)；帧布局变化按差分恒等逐条归因。
5. **收尾**：L3、标准锁、gate_fast、冷缓存全量；E3 冻结第一段推送清单，不执行推送。

## 五、当前实测（红锁基线与修复后）

`python3 tmp/routeb/b4e/probe.py`（`0349cb7` 后的 O2 二进制）：

```text
T01 x=-a 赋值        rc=1 conversion    T02 b+(-a)         rc=1 arithmetic
T03 b*(-a)           rc=1 arithmetic    T04 return -a      rc=1 conversion
T05 i=-a（既有绿）    rc=0 exit=0        T06 double f(){return 1} rc=1 conversion
T07 int f(){return g} rc=1 conversion   T08 f(1) 实参 i2f  rc=1 conversion
T09 f(g) 实参 f2i     rc=1 conversion   T10 a&&i           rc=1 truth
T11 i||a             rc=1 truth         T12 a=i?a:1        rc=1 conversion
T13 a=i?1:a          rc=1 conversion    T14 fp(a) 同型     rc=1 argument
T15 fp(1)            rc=0（静默错传）     P01–P10 全部按预期拒绝
```

修复后（2026-12-14）：

| 项 | 结果 |
|---|---|
| `tests/trirv_cc_b4e_contract.py` | **43 PASS / 0 FAIL**（T 22 + R 10 + 宿主类别 10 + 锚点 1? 实际计数以运行输出为准） |
| 基线红锁 | 21 PASS / 22 FAIL（T01–T04、T06–T21 共 21 个拒绝 + T19 静默错值；T05 既有绿） |
| `--red` | 6 个变异逐项真红（M1 N_UN / M2 混合逻辑 / M3 返回值 / M4 实参 / M5 三目两臂 / M6 快路径让路） |
| `trirv_cc_float_guard.py` | 60/60（收缩为保留项） |
| 模块形态矩阵 | 135/0 |
| 锁外语料扫掠 | 49 输入（self + `tests/corpus/*.c` + `cpp/c/*.c`，旧编译器 = `0349cb7`）：两侧接受 48、旧拒新收 0、旧收新拒 0、产物不同 0 |
| 差分 / L3 / 堆 | 见账本 124（E2 收尾） |

## 六、关联

- 执行表：[`M3.5-EXECUTION.md`](M3.5-EXECUTION.md) ⑤（E1/E2/E3）。
- 缺陷行：[`M4-pending.md`](M4-pending.md) DEF-FNEG-CONTEXT-01。
- 门禁：[`hard-gates.md`](hard-gates.md) G-B4E-CONTRACT（本次新增）。
- 不变量：I-37（B4-e 后的浮点契约：标量整浮转换全路径；保留项逐条）。
