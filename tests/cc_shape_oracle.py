#!/usr/bin/env python3
"""trirv_cc 边界形状预言机（M2-3b 收官批新增；用户 2026-12-07 批准立项，优先）。

背景：dfb71d5 的四处静默错编（VMT/VLA 运行期步长）在 185 套门禁、44 例差分恒等、L3 固定点全绿
的情况下潜伏数个版本——原有测试全是「叶函数 + 寄存器形参 + 纯下标」的形状，没覆盖
「非叶 spillbase>0 × 多维变长指针形参 × 自增自减」这个组合。教训：**门禁数量不等于边界
覆盖；要按形状正交采样**。本套件把高风险维度做成确定性形状矩阵，自动生成合法 C 程序，
期望值分两轨：
  - 宿主对拍轨（kind="host"）：先在宿主编译器上编译运行取期望（每次运行现测，不写死），
    再要求 trirv_cc 接受、产物在 VM 上退出码相同。这一轨的形状**不含三值位运算**
    （TriRV 位运算语义 = 目标模型，宿主值是错的——见 [[trirv-ternary-bitop-golden]]）。
  - 45-trit 黄金轨（kind="golden"）：期望值取 STD-TRV-ABI-01 登记的 VM 实测黄金例，
    不对拍宿主。

v1 覆盖的形状维度（显式清单；v2 扩展为参数化矩阵 + 预处理形状）：
  A. 栈帧：叶（纯寄存器）/ 非叶深调用（spillbase>0）/ 局部 VLA 动态栈帧。
  B. 传参：标量混合、按值返回大结构体（sret）、多维 VMT 指针形参 + p++、va_arg 混合。
  C. 控制流：循环内 VLA + break/continue、跨块 goto、嵌套 switch + case 常量表达式。
  D. 45-trit：移位/按位黄金例（1<<1=3、6^3=0、13&7=4、1|4=4、1^1=2、2<<2=18）。

归属：里程碑全量集（slow 标记，不进 fast lane）——首版约 15 个形状，运行时间以 VM 为主。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import HOSTCC, build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

PRELUDE = """static int inc(int x){ return x + 1; }
static int dbl(int x){ return x * 2; }
static int add3(int a, int b, int c){ return a + b + c; }
"""

# (名字, kind, 正文[, golden 期望])
#   kind="host"   ：宿主现测期望，VM 退出码必须与宿主一致（正文禁位运算——目标模型差异）。
#   kind="golden" ：期望取 STD-TRV-ABI-01 的 VM 黄金例（宿主值不同，不跑宿主）。
SHAPES = [
    # ---- A. 叶函数：纯寄存器基线 ----
    ("leaf_scalar_pure", "host",
     "int main(void){ int a = 3, b = 5; return inc(a) * 10 + dbl(b) + add3(a, b, 1); }"),
    # ---- A+B. 非叶深调用（spillbase>0）：调用者有活性局部，跨调用保存/恢复 ----
    ("nonleaf_deep_call_spill", "host",
     "static int mix(int a, int b, int c, int d, int e, int f){ return a * 7 + b * 6 + c * 5 + d * 4 + e * 3 + f; }\n"
     "int main(void){ int p = 2, q = 3, r = 4, s = 5, t = 6, u = 7; int v = inc(p);\n"
     "  int w = mix(p, q, r, s, t, u); return v * 100 + w + p + q + r + s + t + u; }"),
    # ---- A+B. 局部 VLA 动态栈帧 + 非叶：VLA 尺寸来自实参，函数再调用别人（水位移 + 溢出槽） ----
    ("nonleaf_vla_spill", "host",
     "static int sumv(int *a, int n){ int s = 0; for(int i = 0; i < n; i++) s += a[i]; return s; }\n"
     "static int frame(int n){ int v[n]; for(int i = 0; i < n; i++) v[i] = i + 1;\n"
     "  return sumv(v, n) + inc(n); }\n"
     "int main(void){ return frame(4) * 10 + frame(6) + frame(4) * 0; }"),
    # ---- B. 多维 VMT 指针形参 + 非叶 + p++（dfb71d5 四处根因的组合形状）----
    ("vmt_2d_param_nonleaf_pp", "host",
     "static int fill(int (*p)[3], int rows){ int s = 0;\n"
     "  for(int i = 0; i < rows; i++){ int *row = p[i]; for(int j = 0; j < 3; j++){ row[j] = i * 3 + j; s += row[j]; } }\n"
     "  return s; }\n"
     "static int step(int (*p)[3]){ int *r0 = *p; p++; int *r1 = *p; return r1[0] - r0[0]; }\n"
     "static int use(int n, int m, int (*p)[n][m]){ return p[1][1][2] + p[0][0][1]; }\n"
     "int main(void){ int a[2][3]; int g[2][2][3]; int s = fill(a, 2);\n"
     "  g[1][1][2] = 7; g[0][0][1] = 3;\n"
     "  return (s == 15) * 100 + use(2, 3, g) + a[1][2] + step(a); }"),
    # ---- B. 按值返回大结构体（sret 缓冲）+ 非叶调用者 ----
    ("sret_agg_by_value", "host",
     "struct P { int a, b, c; };\n"
     "static struct P mk(int x){ struct P v; v.a = x; v.b = x + 1; v.c = x + 2; return v; }\n"
     "static int take(struct P v){ return v.a + v.b * 10 + v.c * 100; }\n"
     "int main(void){ struct P v = mk(3); int r = take(v); struct P w = mk(5);\n"
     "  return (r == 543) * 100 + take(w) + v.a + w.c; }"),
    # ---- B. va_arg 混合（int / long long 交错；6 个固定实参 + 可变段）----
    ("vaarg_mixed_int_ll", "host",
     "#include <stdarg.h>\n"
     "static long long mix(int n, ...){ long long s = 0; va_list ap; va_start(ap, n);\n"
     "  for(int i = 0; i < n; i++){ if(i % 2) s += va_arg(ap, long long); else s += va_arg(ap, int); }\n"
     "  va_end(ap); return s; }\n"
     "int main(void){ return mix(6, 1, 2LL, 3, 4LL, 5, 6LL) == 21; }"),
    # ---- C. 循环内 VLA + break / continue（作用域栈水位的普通与 break 形态）----
    ("loop_vla_break_continue", "host",
     "int main(void){ int s = 0;\n"
     "  for(int i = 0; i < 5; i++){ int v[i + 1]; v[i] = i + 1; if(i == 3) break; if(i % 2) continue;\n"
     "    s += v[i]; }\n"
     "  return s == 4 ? 0 : 1; }"),
    # ---- C. 跨块 goto（跳出带 VLA 的块再跳回；两跳落地）----
    ("goto_across_vla_blocks", "host",
     "int main(void){ int s = 0; int k = 0;\n"
     "  { int a[3]; a[0] = 1; a[2] = 2; if(a[0] + a[2] == 3) goto L1; s += 100; }\n"
     "L1: { int b[2]; b[0] = 4; b[1] = 5; s += b[0] + b[1]; k = 1; }\n"
     "  if(!k) goto L1; return s == 9 ? 0 : 1; }"),
    # ---- C. 嵌套 switch + case 常量表达式（B3 形状：三目/算式 case）----
    ("nested_switch_case_expr", "host",
     "enum { E0 = 2, E1 = E0 * 3 };\n"
     "int main(void){ int s = 0;\n"
     "  for(int i = 0; i < 4; i++){ switch(i){ case 0: s += 1; break; case E0: s += 2; break;\n"
     "    case E1 - 3: s += 4; break; default: switch(i * 2){ case 6: s += 8; break; default: s += 16; } } }\n"
     "  return s == 23 ? 0 : 1; }"),
    # ---- D. 45-trit 黄金例（STD-TRV-ABI-01；宿主值不同，不跑宿主）----
    ("golden_shift_shl", "golden",
     "int main(void){ return 1 << 1; }", 3),
    ("golden_xor_cancel", "golden",
     "int main(void){ return 6 ^ 3; }", 0),
    ("golden_and_min", "golden",
     "int main(void){ return 13 & 7; }", 4),
    ("golden_or_max", "golden",
     "int main(void){ return 1 | 4; }", 4),
    ("golden_xor_pairs", "golden",
     "int main(void){ return 1 ^ 1; }", 2),
    ("golden_shl_two", "golden",
     "int main(void){ return 2 << 2; }", 18),
]


def run(cmd, timeout=120):
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr


PORT_INC = os.path.join(ROOT, "cpp", "c", "port")   # guest 头（stdarg.h 等）


def host_oracle(path, exe):
    rc, msg = run([HOSTCC, "-std=c23", "-w", path, "-o", exe], 120)
    if rc != 0:
        return None, msg.strip()[-160:]
    r = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True, timeout=60)
    return r.returncode & 0xff, ""


def vm_exit(trv):
    r = subprocess.run([VM, trv], cwd=ROOT, capture_output=True, text=True, timeout=120)
    if "exit=" in r.stderr:
        return int(r.stderr.split("exit=")[-1].split()[0]) & 0xff
    return None


def main():
    cc = os.environ.get("TRV_CC_BIN") or build_host_cc()
    d = _bootstrap.run_dir()
    ok = bad = nhost = ngold = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:300]))

    for ent in SHAPES:
        name, kind, body = ent[0], ent[1], ent[2]
        s = os.path.join(d, "shape_%s.c" % name)
        with open(s, "w") as fp:
            fp.write(PRELUDE + body + "\n")
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        if kind == "host":
            nhost += 1
            exe = s[:-2] + ".host"
            hval, herr = host_oracle(s, exe)
            check("宿主 oracle %s" % name, hval is not None, "宿主编不过 %s" % herr)
            if hval is None:
                continue
            rc, msg = run([cc, "-I", PORT_INC, os.path.relpath(s, ROOT), os.path.relpath(trv, ROOT)])
            got = vm_exit(trv) if rc == 0 and os.path.exists(trv) else None
            check("形状 %s：trirv_cc 编过并 VM 得 %s" % (name, hval),
                  got == hval, "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))
        else:
            ngold += 1
            want = ent[3]
            rc, msg = run([cc, "-I", PORT_INC, os.path.relpath(s, ROOT), os.path.relpath(trv, ROOT)])
            got = vm_exit(trv) if rc == 0 and os.path.exists(trv) else None
            check("黄金 %s：VM 得 %d（STD-TRV-ABI-01；宿主值不同不对拍）" % (name, want),
                  got == want, "rc=%r vm=%r %s" % (rc, got, msg.strip()[-200:]))

    print("trirv_cc 边界形状预言机（M2-3b 收官批）：%d PASS / %d FAIL（宿主对拍 %d + 45-trit 黄金 %d）"
          % (ok, bad, nhost, ngold))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
