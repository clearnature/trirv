# M4-1a host/guest 字节恒等矩阵（2026-12-24）

状态：**已落地，测试契约（未改 `cc/cc.c` 语义）**。文件 `tests/cc_host_matrix.py`（fast 套件）；依据 [`m4-1-cc-host-eval.md`](m4-1-cc-host-eval.md) §3 与 [`w52-post-b3-eval.md`](w52-post-b3-eval.md) §2。

## 一、契约

- 固定 `cc_host = build_host_cc()`（宿主原生编译出的 `trirv_cc`）与 VM guest `stage1`（`cc_host` 编 `cc/cc.c` → `stage1.trv`，VM 内执行；构建复用 `tests/cc_deep.py` 的 `build_stage0`）。
- 同一输入源与相对路径分别双侧编译；编译子进程显式去掉 `TRV_DIAG_COL` / `TRV_CTX`，保留默认诊断契约。
- 判定：
  - 正例：`rc_host == rc_guest == 0`，两侧 `.trvo` 逐字节相同（允许 0 字节差异报告首个偏移）；
  - 负例：`rc_host == rc_guest != 0`，两侧产物存在性一致，诊断文本去掉 VM 运行脚注 `[TriRV C VM] ...` 后逐字相同。

## 二、矩阵（14 输入：11 正例 + 3 负例）

| 类别 | tag | 覆盖/结果 |
|---|---|---|
| sizeof | `sizeof-int-types` | `char/short/int/long/long long` 有无符号、`void*/char*/int*`、`_Bool/float/double`；恒等 809 B |
| 45-trit 边界（宿主 `__int128` vs guest `tri_wide`） | `int45-boundary` | `3^44`、`unsigned` 上界 `0u-1u`、负值；恒等 818 B |
| 边界 | `long-long-arith` | `long long` 乘/除/模/回绕边界计算；恒等 645 B |
| char 符号 | `char-signedness` | `char`(无符号)/`signed char`/`unsigned char`/`_Bool` 转换；恒等 539 B |
| 移位/位运算 | `trit-shifts-bitops` | `<<`、`>>`、`& | ^ ~` 与无符号/有符号混合；恒等 779 B |
| 常量折叠 | `const-fold-enum` | enum、`_Static_assert`、静态数组初值、switch/case；恒等 497 B |
| TF45 浮点字面量 | `tf45-float-lits` | 全局/局部 `double`/`float` 十进制字面量（含长尾数）；恒等 2,424 B |
| 结构布局 | `struct-layout` | 混合宽度/嵌套/数组/指针成员、全局聚合初值与局部拷贝；恒等 1,160 B |
| 布局 | `union-enum-layout` | union 重叠布局、enum 值、局部 union 拷贝；恒等 555 B |
| `.trvo` 重定位/编码 | `globals-strings-reloc` | 字符串/二维数组/指针表/结构体指针/函数指针全局重定位；恒等 1,729 B |
| 控制流/数组 | `arrays-and-control` | 二维数组初始化、for/while/do/递归/位与条件；恒等 3,675 B |
| 负例诊断 | `lit-overflow-3p45` | 3^45 超 45-trit 字面量：双侧 rc=1、诊断 `literal overflow: ... exceeds 45-trit word (3^45)` |
| 负例诊断 | `hex-float-reject` | hex float `0x1p3`：双侧 rc=1、`TRV-TEMP-FLOAT-GUARD` 诊断同文 |
| 负例诊断 | `syntax-missing-expr` | 缺表达式语法错 + token 上下文：双侧 rc=1、诊断同文 |

## 三、验证与变异

- 正常：**15 PASS / 0 FAIL**（S 覆盖检查 + 14 例），实测 **2.63s**（含构 stage1）。
- `--red`：**8 PASS / 0 FAIL**——矩阵缺类别、比较器基线、单字节差、rc 差、负例诊断差、负例被接受、VM 脚注归一化（同诊断不误报）。
- 首轮负例出现假红：host 诊断无 VM 脚注、guest 诊断末尾带 `[TriRV C VM] 实例=1 指令=... 时间=...`；核对全文后确认编译器诊断正文逐字相同，仅脚注差异，比较器已归一化（非修正编译器）。
- 提交钩子 `.githooks/pre-commit --fast`：**283 套 451.0s 全绿**（PASS 283 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0；日志 `tmp/w52_probe/t2_commit.log`；提交 `c928d70`）。
- 未改 `cc/cc.c`（sha16 `5a4e237699e47fd1` 不变）：heap **14,106,636 = 28.064%**、`diffid`、golden、`BASE-A2` 350/353 均沿用 B3-1；full 306 套留里程碑/pre-push。

## 四、边界

- 只加测试/契约，不改编译器语义；本矩阵未发现 host/guest 语义差（14/14 输入一致）。
- 不新造 `cc_host` 编译器、不做 Tier 0 成员表（M4-1b 后续）；不在 M4-1a 里改 `cc/cc.c`。
- 矩阵将来发现差异：先归因 host/guest 语义差、记录后按缺陷子批修，不先放宽锁；`VM 脚注` 只在诊断比较时剥离，产物字节比较不剥离。
