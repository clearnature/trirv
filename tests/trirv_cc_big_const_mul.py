#!/usr/bin/env python3
"""trirv_cc 大常量乘法契约（D1/D2 回归；2026-12-08 用户缺陷裁决）。

背景：常数乘法强度削减的成本函数 `mul_chain_cost` 里 `n += (int)(ac-k);`
在 3^30 量级把 6.5e13 的余数截断回绕成小值/负值 → 误判 ≤12 条预算 →
`mul_const_into` 的余数逐单位循环发射 6.5e13 条 ADD → OUT 无上限 →
SIGSEGV/20GB。根因修复：成本函数余数用 long long 判预算、超阈值直接回
通用乘法；`rec_push` 加记录上限（TRV_REC_MAX 仅供本套件做可控报错回归）。

覆盖：
  1. 3^20 / 3^30 / 负常量 / 混合乘法：编译须在 20s 内完成，VM 退出码 = 宿主；
  2. TRV_REC_MAX=8 的程序必须可控报错 exit(125)（不得崩溃/挂死）。

TRV-RESTRICTED-SYNTAX: large-const-boundary | scope: 仅本专用套件，不扩散到常规语料 | intent: DEF-MUL-01/02/OUT-01 回归；3^20/3^30 级常量不是典型业务写法
"""
import os
import subprocess
import sys
import time

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def build():
    from _build_cache import build_host_cc
    return build_host_cc()


CASES = [
    ("mul_3_20", 'int main(void){ long long a=3; return (int)((3486784401LL*a) % 100); }'),
    ("mul_3_30", 'int main(void){ long long a=3; return (int)((205891132094649LL*a) % 100); }'),
    ("mul_3_30_neg", 'int main(void){ long long a=3; return (int)(((-205891132094649LL)*a) % 100 + 100) % 100; }'),
    ("mul_mix", 'int main(void){ long long a=3; return (int)((205891132094649LL*a + 3486784401LL*a) % 100); }'),
    ("mul_var_rhs", 'int main(void){ long long a=7; long long r=a*205891132094649LL; return (int)(r % 97); }'),
]

# 幅值扫描（同类缺陷外推，2026-12-08 用户要求）：3^0..3^30 全覆盖成本函数
# 的余数回绕区与规模守卫边界；两侧操作数顺序、除法/取模一并覆盖。
for _k in range(0, 31):
    _c = 3 ** _k
    CASES.append(("sweep_%02d_l" % _k,
                  'int main(void){ long long a=%d; return (int)(((%dLL)*a) %% 97); }' % (_k % 7 + 1, _c)))
    CASES.append(("sweep_%02d_r" % _k,
                  'int main(void){ long long a=%d; return (int)((a*(%dLL)) %% 97); }' % (_k % 7 + 1, _c)))
for _c in (4095, 4096, 4097, 2187, 4374, 6561, 1594323, 14348907):
    CASES.append(("edge_%d" % _c,
                  'int main(void){ long long a=5; return (int)(((%dLL)*a) %% 89); }' % _c))
for _k in (0, 5, 15, 20, 25, 30):
    _c = 3 ** _k
    CASES.append(("divmod_%02d" % _k,
                  'int main(void){ return (int)((123456789012345LL / %dLL + 123456789012345LL %% (%dLL)) %% 83); }' % (_c, _c)))


def host_exit(cf):
    exe = cf + ".host"
    subprocess.run(["cc", "-std=gnu11", "-O0", cf, "-o", exe],
                   check=True, capture_output=True)
    return subprocess.run([exe], capture_output=True).returncode & 0xFF


def main():
    cc = build()
    d = _bootstrap.run_dir()
    ok = fail = 0

    for name, src in CASES:
        cf = os.path.join(d, name + ".c")
        tf = os.path.join(d, name + ".trv")
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        t0 = time.time()
        try:
            c = subprocess.run([cc, cf, tf], capture_output=True, text=True,
                               timeout=20)
        except subprocess.TimeoutExpired:
            print("FAIL %-14s 编译超时（疑似 mul 展开失控）" % name)
            fail += 1
            continue
        dt = time.time() - t0
        if c.returncode != 0:
            print("FAIL %-14s compile rc=%d %s" % (name, c.returncode, c.stderr.strip()[:120]))
            fail += 1
            continue
        want = host_exit(cf)
        v = subprocess.run([VM, tf], capture_output=True, text=True, timeout=60)
        if "exit=" not in v.stderr:
            print("FAIL %-14s vm 无 exit（%s）" % (name, v.stderr.strip()[:100]))
            fail += 1
            continue
        got = int(v.stderr.split("exit=")[-1].split()[0]) & 0xFF
        if got != want:
            print("FAIL %-14s exit=%d want=%d（宿主）" % (name, got, want))
            fail += 1
            continue
        if dt > 5.0:
            print("FAIL %-14s 编译 %.1fs > 5s（展开未回退通用乘法）" % (name, dt))
            fail += 1
            continue
        print("PASS %-14s exit=%d（%.0fms）" % (name, got, dt * 1000))
        ok += 1

    # D2：记录上限可控报错（TRV_REC_MAX 仅供本套件）
    cf = os.path.join(d, "rec_cap.c")
    tf = os.path.join(d, "rec_cap.trv")
    with open(cf, "w") as fp:
        fp.write("int g;\nint main(void){\n")
        for i in range(12):
            fp.write("  g=%d;\n" % i)
        fp.write("  return g;\n}\n")
    env = os.environ.copy()
    env["TRV_REC_MAX"] = "8"
    try:
        c = subprocess.run([cc, cf, tf], capture_output=True, text=True,
                           timeout=20, env=env)
    except subprocess.TimeoutExpired:
        print("FAIL rec_cap        记录上限未生效（超时）")
        fail += 1
    else:
        if c.returncode == 125 and "记录数超上限" in c.stderr:
            print("PASS rec_cap        可控报错 exit=125")
            ok += 1
        else:
            print("FAIL rec_cap        rc=%d stderr=%s" % (c.returncode, c.stderr.strip()[:120]))
            fail += 1

    print("大常量乘法契约：%d PASS / %d FAIL" % (ok, fail))
    return 0 if fail == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
