#!/usr/bin/env python3
"""tri-tcc P2：TRVOBJ 目标文件 + 多 TU 链接端到端。

被测：`tinycc/trirv-tcc -c -o X.trvo` 的可重定位目标，以及
`trirv-tcc -o prog.trv a.trvo b.trvo` 的链接模式。

覆盖：
  1. 两 TU 函数调用（跨对象 JAL 补丁）
  2. rodata/data/全局指针重定位
  3. 两个 TU 各自的 static 同名函数（局部符号不串）
  4. 未定义引用 -> 链接期 exit 1
  5. 重复强符号 -> 链接期 exit 1

注意：本套件用宿主 tri-tcc 快跑；guest 自举链另行验收。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
TCC = os.path.join(ROOT, "tinycc/trirv-tcc")
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
CFLAGS = ["-nostdlib", "-nostdinc", "-D__TRIRV__=1"]
passed = 0
failed = 0


def check(name, got, want):
    global passed, failed
    if got == want:
        passed += 1
        print("PASS %s: %r" % (name, got))
    else:
        failed += 1
        print("FAIL %s: got=%r want=%r" % (name, got, want))


def run(cmd, timeout=60):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          timeout=timeout)


def compile_obj(d, name, src):
    path = os.path.join(d, name + ".c")
    open(path, "w").write(src)
    out = os.path.join(d, name + ".trvo")
    r = run([TCC, "-c"] + CFLAGS + [path, "-o", out])
    return out, r


def link(d, name, objs):
    out = os.path.join(d, name + ".trv")
    r = run([TCC, "-o", out] + objs)
    return out, r


def run_trv(path):
    return run([VM, "-m", "1000000", path], timeout=30).returncode


def main():
    if not os.path.exists(TCC):
        print("SKIP: trirv-tcc not built")
        return 0
    d = _bootstrap.scratch("tcc_multi_tu")
    os.makedirs(d, exist_ok=True)

    # 1. 跨 TU 函数调用
    a, ra = compile_obj(d, "p2_call_a", "int f(int x){ return x + 1; }\n")
    m, rm = compile_obj(d, "p2_call_m",
                        "int f(int); int main(void){ return f(41); }\n")
    check("obj a rc", ra.returncode, 0)
    check("obj main rc", rm.returncode, 0)
    check("obj magic", open(a, "rb").read(8), b"TRVOBJ1\n")
    trv, rl = link(d, "p2_call", [m, a])
    check("link call rc", rl.returncode, 0)
    check("link call run", run_trv(trv), 42)

    # 2. data/rodata/指针重定位 + static 同名（对象内局部）
    a2, r2 = compile_obj(d, "p2_data_a", r'''
int g = 7;
int *gp = &g;
char msg[] = "abc";
static int helper(int x){ return x + 1; }
int getg(void){ return *gp + helper(0); }
int first(void){ return msg[0]; }
''')
    m2, rm2 = compile_obj(d, "p2_data_m",
                          "int getg(void); int first(void);\n"
                          "int main(void){ return getg() + first() - 97; }\n")
    check("obj data rc", r2.returncode, 0)
    check("obj data main rc", rm2.returncode, 0)
    trv2, rl2 = link(d, "p2_data", [m2, a2])
    check("link data rc", rl2.returncode, 0)
    check("link data run", run_trv(trv2), 8)

    # 2b. bss 全局数组（零初始化段）
    b1, rb1 = compile_obj(d, "p2_bss_a",
                          "int arr[4];\n"
                          "int set(void){ arr[0] = 5; return arr[0]; }\n")
    bm, rbm = compile_obj(d, "p2_bss_m",
                          "int set(void); int main(void){ return set(); }\n")
    check("obj bss rc", (rb1.returncode, rbm.returncode), (0, 0))
    trvb, rlb = link(d, "p2_bss", [bm, b1])
    check("link bss rc", rlb.returncode, 0)
    check("link bss run", run_trv(trvb), 5)

    # 2c. alignas 全局跨 TRVOBJ（v2 段对齐字段）
    al, ral = compile_obj(d, "p2_align_a",
                          "_Alignas(16) static int a16;\n"
                          "int align_val(void){ return (long)&a16 % 144; }\n")
    am, ram = compile_obj(d, "p2_align_m",
                          "int align_val(void); int main(void){ return align_val(); }\n")
    check("obj align rc", (ral.returncode, ram.returncode), (0, 0))
    trva, rla = link(d, "p2_align", [am, al])
    check("link align rc", rla.returncode, 0)
    check("link align run", run_trv(trva), 0)

    # 3. 两个 TU 同名 static 函数
    s1, rs1 = compile_obj(d, "p2_static1",
                          "static int h(int x){return x+1;}\n"
                          "int f1(void){return h(1);}\n")
    s2, rs2 = compile_obj(d, "p2_static2",
                          "static int h(int x){return x+2;}\n"
                          "int f2(void){return h(2);}\n")
    sm, rsm = compile_obj(d, "p2_static_m",
                          "int f1(void); int f2(void);\n"
                          "int main(void){ return f1()*10 + f2(); }\n")
    check("static objs rc", (rs1.returncode, rs2.returncode, rsm.returncode),
          (0, 0, 0))
    trv3, rl3 = link(d, "p2_static", [sm, s1, s2])
    check("link static rc", rl3.returncode, 0)
    check("link static run", run_trv(trv3), 24)

    # 4. 未定义
    miss, rmiss = compile_obj(d, "p2_miss",
                              "int missing(void); int main(void){return missing();}\n")
    check("undefined obj rc", rmiss.returncode, 0)
    _, rl4 = link(d, "p2_miss", [miss])
    check("undefined link rc", rl4.returncode, 1)
    check("undefined msg", "unresolved reference" in (rl4.stdout + rl4.stderr), True)

    # 5. 重复强符号
    d1, rd1 = compile_obj(d, "p2_dup1", "int dup(void){return 1;}\n")
    d2, rd2 = compile_obj(d, "p2_dup2", "int dup(void){return 2;}\n"
                                        "int main(void){return dup();}\n")
    check("dup objs rc", (rd1.returncode, rd2.returncode), (0, 0))
    _, rl5 = link(d, "p2_dup", [d2, d1])
    check("dup link rc", rl5.returncode, 1)
    check("dup msg", "duplicate symbol" in (rl5.stdout + rl5.stderr), True)

    print("tcc multi-tu: %d PASS / %d FAIL" % (passed, failed))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
