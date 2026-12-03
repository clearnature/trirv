# TF45 尾数精确算术修复（2026-12-03）

## 1. 症状

宿主/guest 编译器都出现：

```c
double d = 2.0;
(int)(d * 8.0)   /* 旧 VM: 15；正确: 16 */
```

同时 `d * 8.0 == 16.0` 为真。矛盾点：比较器用 TF45→double 近似判等，
而 C 的 `(int)` cast 走 `tf_to_i128_trunc`，按真实 raw 截断。

## 2. 根因

TF45 的规范表示是：

```text
value = ± M × 3^(E - bias - (mant_trits-1)),  M ∈ [3^(mant-1), 3^mant)
```

旧 `tf_mul` 把两个尾数先经 `tf_dec` 变成宿主 `double` 再相乘，然后
`tf_norm` 重新编码。34-trit 尾数的乘积超过 53-bit 时：

1. 宿主 FPU 先做一次 round-to-nearest；
2. `tf_norm`/`tf_compose` 再做一次舍入。

2.0×8.0 的精确 raw 是 `...446`，旧路径得到 `...445`（低 1 ulp）。
`tf_cmp` 把两边都转 double，仍显示相等；`(int)` 按 raw 截断得到 15。

进一步，`100.5` 在 guest 常量池中比 host 少 1 ulp：`tf_add(100, 0.5)`
也走 double 对阶。旧乘法把这个误差“抹平”成 201；乘法精确化后暴露为
`200.999...`，cast 得 200。因此根因是**加法和乘法都不是整数精确**。

## 3. 修复

`trirv_float.h`（C VM）与 `trirv_float.py`（oracle）同步：

### 3.1 乘法

- 直接取 `M_a`、`M_b` 整数相乘（<3^68，`__uint128_t` 可装）；
- 指数相加，尾数按 3 的幂归一到 34 trit；
- 丢弃位做 round-to-nearest（half-up），进位到 `3^mant` 时再归一；
- 零/Inf/NaN/符号按 IEEE 规则处理；
- 不再经过 `tf_dec` 的 double 尾数。

### 3.2 加法

- 取**较小阶码** `E0=min(Ea,Eb)` 做公共指数；
- 较大尾数乘 `3^(E-E0)`，整数精确对齐；
- 对齐后整数加减，再归一到 34 trit、round-to-nearest；
- 若结果 `<P_NORM`，左移尾数并降阶（否则 `1.5-2.25=-0.75` 会被
  `P_NORM` 顶替成 `-1`）；
- 指数差 >44 时保留旧 double fallback（差已 <1 ulp）；这是规模上限，
  不是语义捷径；
- `subtract` 的符号在精确路径中显式异或。

### 3.3 为什么不动 TCC 框架

改动只在 TriRV 浮点表示/运算核心，`tccgen`/`tri-gen` 的调用约定、
指令选择、框架结构未改；`gen_cvt_ftoi` 仍发 `FCVT.W.T`，VM 仍按
C cast 向零截断。

## 4. 回归

- `trirv_float_vm_cvt.py` 新增：
  * `fmul_exact_cast`：2.0×8.0 的 `(int)`=16、long long=16；
  * `fadd_exact_100_5`：100+0.5 的 raw 正确，`(int)(x*2)=201`；
- `trirv_float_isa_e2e.py`：39/39，C/Python 双 VM 同 raw；
- `trirv_float_libc_e2e.py`：4928/4928；
- `trirv_guest_float_const.py`：guest 大常量回归通过；
- Mersenne 套件：`3^60 + 4e12` 由旧“不可分辨”改为整数分辨，16/16。

## 5. 已知边界

`tf_add` 的精确对齐上限为指数差 44（3^44 装进 `__uint128_t`）。
超过 44 的差远小于 1 ulp，走原 double fallback；若要全指数域严格
正确舍入，需引入更宽的整数/守卫位实现，单列为后续任务。

## 6. 2026-12-03 第二轮：div/sqrt/宽 gap 收口

第一轮只修了 mul 和小 gap add；本轮继续：

- `tf_add` 指数差 >44：小项 <3^-11 ulp，精确结果就是较大操作数；
  删除 `tf_scale_down` 的 double fallback。
- `tf_divf`：`Ma×3^40/Mb` 整数商 + 余数，按 34 trit round-to-nearest；
- `tf_sqrt`：取奇偶配平的 `k∈{34,35}`，`A=M×3^k` 整数 `isqrt`，
  用 `4A` vs `(2q+1)^2×3^(2j)` 舍入；
- `tf_cmp`：按 `(sign,E,M)` 直接比较，删除 log/double 近似；
- Python `f_add/f_div/f_sqrt/f_cmp` 同步；`tf_scale_down` 已删除；
- `trirv_float_arith_fuzz.py` 扩到 add/sub/mul/div/sqrt×2/cmp×6，
  3000 组随机 raw 0 mismatch。

至此 TF45 **有限数** add/mul/div/sqrt/cmp 均走整数尾数；仅 `tf_sqrt`
保留一个理论不可达的 `j<0` 防御分支（正规化 M 下 j≥0）。
