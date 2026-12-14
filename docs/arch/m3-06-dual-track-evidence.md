# M3-06 双轨恒等重验证据（2026-12-14）

`hir_body_stmt` 修复（`d3ce8a7`）后，M3-06b–06e 的双轨恒等结论全部重跑。**此前各批结论作废**：
函数体恒为 `N_BLOCK` 而谓词要求 `N_RETURN`，IR 路径从未启用，所谓“双轨恒等”是旧路径与自身比较
（假绿）；规则已固化在 `docs/hard-gates.md` 的 G-NOT-VACUOUS。

## 一、逐组结果（`tests/hir_dual.py`，87/0）

| 用例 | `ir` | IR 路径 | 两轨产物 |
|---|---|---|---|
| `single_int` | 1 | 启用 | 相同 |
| `zero` | 1 | 启用 | 相同 |
| `multi` | 2 | 启用 | 相同 |
| `param_ret` | 0 | 回退 | 相同 |
| `char_fallback` | 0 | 回退 | 相同 |
| `bool_fallback` | 0 | 回退 | 相同 |
| `global_use` | 1 | 启用 | 相同 |
| `arith_add` | 1 | 启用 | 相同 |
| `arith_sub` | 1 | 启用 | 相同 |
| `arith_mul` | 1 | 启用 | 相同 |
| `arith_div` | 1 | 启用 | 相同 |
| `arith_mod` | 1 | 启用 | 相同 |
| `arith_nest` | 1 | 启用 | 相同 |
| `arith_deep` | 1 | 启用 | 相同 |
| `arith_mul_var_fallback` | 0 | 回退 | 相同 |
| `cmp_lt` | 1 | 启用 | 相同 |
| `cmp_le` | 1 | 启用 | 相同 |
| `cmp_gt` | 1 | 启用 | 相同 |
| `cmp_ge` | 1 | 启用 | 相同 |
| `cmp_eq` | 1 | 启用 | 相同 |
| `cmp_ne` | 1 | 启用 | 相同 |
| `un_neg` | 1 | 启用 | 相同 |
| `un_lnot` | 1 | 启用 | 相同 |
| `un_bnot` | 1 | 启用 | 相同 |
| `cmp_in_arith` | 1 | 启用 | 相同 |
| `lnot_of_cmp` | 1 | 启用 | 相同 |
| `mul_literal_one_side_fallback` | 0 | 回退 | 相同 |
| `cast_int` | 1 | 启用 | 相同 |
| `cast_long` | 1 | 启用 | 相同 |
| `cast_short` | 1 | 启用 | 相同 |
| `cast_unsigned` | 1 | 启用 | 相同 |
| `cast_char_300` | 1 | 启用 | 相同 |
| `cast_char_small` | 1 | 启用 | 相同 |
| `cast_of_arith` | 1 | 启用 | 相同 |
| `cast_of_cmp` | 1 | 启用 | 相同 |
| `cast_nested` | 1 | 启用 | 相同 |
| `cast_double_fallback` | 0 | 回退 | 相同 |
| `mem_global_scalar` | 1 | 启用 | 相同 |
| `mem_deref_ptr` | 1 | 启用 | 相同 |
| `mem_array_index` | 1 | 启用 | 相同 |
| `mem_member_arrow` | 1 | 启用 | 相同 |
| `mem_mixed` | 1 | 启用 | 相同 |
| `mem_local_fallback` | 0 | 回退 | 相同 |

- 用例 43 个：**36 个覆盖形态 `ir>0`**，**7 个显式回退形态 `ir==0`**（形参局部、char/_Bool 窄返回、
  变量×字面量乘法、字面量一侧乘法、double 目标强转、局部变量访存）；
- 全部 43 个用例两轨 `.trvo` **逐字节相同**；corpus 扫掠 5 个输入两轨 0 差异；
- 分组对应：字面量组（06b）、算术组（06c-1）、比较/一元组（06c-2）、转换/访存组（06c-3）；
  每组都有启用断言，不再有“只比旧路径”的用例。

## 二、结论

1. 已覆盖的表达式形状在**真正启用**后仍与旧路径逐字节相同——06c 落地的发射镜像（`eval_leaf`/
   `eval_bin`/`emit_rel_u`/`addr_of`/`load_glob`）是正确的。
2. 回退形态是**显式声明**的（谓词拒绝），不是静默漏接；`hir_dual` 同时断言「该启用的启用、
   该回退的回退」。
3. 覆盖面仍窄：`tools/x1_preflight.py` 实测 77 个降级 C 的 513 个函数只有 23 个（4.5%）走 IR；
   X1（IR 直出对拍）阻塞在 F2-b/F3（语句与局部变量 IR），见
   [`x1-preflight.md`](x1-preflight.md)。

## 三、复现

```sh
python3 tests/hir_dual.py          # 87 PASS / 0 FAIL
python3 tools/x1_preflight.py      # 23/513 函数，0 差异
```
