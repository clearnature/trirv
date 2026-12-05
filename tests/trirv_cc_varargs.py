#!/usr/bin/env python3
"""trirv_cc 变参调用契约（第一批 1.4 根修，2026-12-04）。

背景：fn_is_variadic() 过去只认「本编译单元见过的原型」。未给原型的变参调用
（stdio.h 曾缺 sprintf；经 .trvo 导入的函数不带变参标志；经函数指针的调用）
被当定参编译、不建 t6 变参数块 → 被调方 va_list 读到垃圾且无任何诊断。
自举 stage1 的 type_to_string 经 sprintf 产出乱码类型名，即此缺陷的直接后果。

契约：
  A. 接受且运行正确
     - 未声明 / `()` 声明的导入变参函数（TRVO `FUNC name nparams v` 标志）
     - 带原型、同单元后定义的变参函数
     - 经函数指针调用变参函数：局部指针 / 形参 / (*p)(...) 形态
     - 经函数指针调用定参函数不受影响
  B. TRVO 文本契约：变参函数带 v、定参函数不带
  C. 已知签名的非变参函数：实参多于/少于形参 → 硬报错（行号 + 函数名 + 个数），
     不出产物；main 无参调用豁免
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as fp:
        fp.write(text)
    return path


def run(cmd, **kw):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       timeout=180, **kw)
    return r.returncode, (r.stdout + r.stderr), r.stdout


def vm_output(text):
    return [ln for ln in text.split("\n") if ln and not ln.startswith("[TriRV C VM]")]


SUM_DEF = """
#include <stdarg.h>
int sum(int n, ...){
    va_list ap; int s = 0;
    va_start(ap, n);
    for(int i = 0; i < n; i++) s += va_arg(ap, int);
    va_end(ap);
    return s;
}
"""


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    sub = os.path.join(d, "va")
    os.makedirs(sub, exist_ok=True)
    inc = ["-I", "cpp/c/port"]

    rt = os.path.join(sub, "rt.trvo")
    rc, msg, _ = run([cc, os.path.join(ROOT, "cpp/c/port/tri_port_rt.c"), rt] + inc)
    if rc != 0:
        print("  FAIL [rt 库构建] %s" % msg.strip()[:200])
        return 1
    mini = put(os.path.join(sub, "mini.c"), """
#include <stdarg.h>
int vsum(int n, ...){
    va_list ap; int s = 0;
    va_start(ap, n);
    for(int i = 0; i < n; i++) s += va_arg(ap, int);
    va_end(ap);
    return s;
}
int vadd2(int a, int b){ return a + b; }
int nvoid(void){ return 5; }
""")
    minio = os.path.join(sub, "mini.trvo")
    rc, msg, _ = run([cc, mini, minio] + inc)
    if rc != 0:
        print("  FAIL [mini 库构建] %s" % msg.strip()[:200])
        return 1
    # rt 的函数体引用 malloc/free（libc）与 strchr/memcpy（musl）。此前这里只链 rt + mini：
    # 那些调用点被汇编器静默编成「跳转到自己」，只因测试程序没走到才没暴露；最终编码轮的
    # 未定义标签现为硬错误（2026-12-05），运行库须链全——与生产拓扑同形：libc + musl + rt。
    base = []
    for name, src in (("libc", "cc/trirv_libc.c"), ("musl", "cc/trirv_musl.c")):
        p = os.path.join(sub, name + ".trvo")
        rc, msg, _ = run([cc, os.path.join(ROOT, src), p] + inc)
        if rc != 0:
            print("  FAIL [%s 库构建] %s" % (name, msg.strip()[:200]))
            return 1
        base += ["-l", p]
    libs = base + ["-l", rt, "-l", minio]

    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:300]))

    def build(name, src, extra=None):
        s = put(os.path.join(sub, name + ".c"), src)
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        rc, msg, out = run([cc, s, trv] + libs + inc + list(extra or []))
        return s, trv, rc, msg, out

    def expect_run(tag, name, src, want_out, want_exit=0):
        s, trv, rc, msg, _ = build(name, src)
        if rc != 0:
            check(tag, False, "compile rc=%r %s" % (rc, msg.strip()[:240]))
            return
        rc2, msg2, out = run([VM, trv])
        got = vm_output(out)
        exit_code = rc2 & 0xff
        check(tag, exit_code == want_exit and got == want_out,
              "exit=%r want=%r out=%r want=%r %s" % (exit_code, want_exit, got, want_out,
                                                     msg2.strip()[:120]))

    def expect_reject(tag, name, src, needles):
        s, trv, rc, msg, _ = build(name, src)
        check(tag, rc != 0 and all(x in msg for x in needles) and not os.path.exists(trv),
              "rc=%r artifact=%s msg=%r" % (rc, os.path.exists(trv), msg.strip()[:240]))

    # ---------- A. 接受且运行正确 ----------
    expect_run("导入变参函数：未声明（C89 隐式声明）", "a1", """
int printf(const char *fmt, ...);
char buf[8];
int main(void){
    int n = sprintf(buf, "%s", "char");
    printf("[%s] %d\\n", buf, n);
    return n != 4;
}
""", ["[char] 4"])

    expect_run("导入变参函数：`()` 无原型声明", "a2", """
int printf();
int sprintf();
char buf[8];
int main(void){
    int n = sprintf(buf, "%s", "k");
    return printf("%s%d\\n", buf, n) != 3;
}
""", ["k1"])

    expect_run("带原型（stdio.h）的变参调用", "a3", """
#include <stdio.h>
int main(void){
    char b[16];
    snprintf(b, 16, "%d", 7);
    sprintf(b + 1, "%s", "yz");
    return !(b[0] == '7' && b[1] == 'y' && b[2] == 'z' && b[3] == 0);
}
""", [])

    expect_run("同单元后定义的变参函数（调用点无原型）", "a4", """
int printf(const char *fmt, ...);
int main(void){
    int r = sum(3, 1, 2, 3);
    printf("%d\\n", r);
    return r != 6;
}
""" + SUM_DEF, ["6"])

    expect_run("经局部函数指针调用变参函数", "a5", """
int printf(const char *fmt, ...);
""" + SUM_DEF + """
int main(void){
    int (*p)(int, ...) = sum;
    int r = p(3, 1, 2, 3);
    int q = sum(2, 10, 20);
    printf("%d %d\\n", r, q);
    return !(r == 6 && q == 30);
}
""", ["6 30"])

    expect_run("经函数指针形参调用变参函数", "a6", """
int printf(const char *fmt, ...);
""" + SUM_DEF + """
int run(int (*cb)(int, ...), int k){ return cb(3, k, k + 1, k + 2); }
int main(void){
    int r = run(sum, 10);
    printf("%d\\n", r);
    return r != 33;
}
""", ["33"])

    expect_run("(*p)(...) 形态调用变参函数", "a7", """
int printf(const char *fmt, ...);
""" + SUM_DEF + """
int main(void){
    int (*p)(int, ...) = sum;
    int r = (*p)(4, 1, 1, 1, 1);
    printf("%d\\n", r);
    return r != 4;
}
""", ["4"])

    expect_run("经函数指针调用定参函数不受影响", "a8", """
int printf(const char *fmt, ...);
int add2(int a, int b){ return a + b; }
int apply(int (*f)(int, int), int x, int y){ return f(x, y); }
int main(void){
    int (*q)(int, int) = add2;
    int r = apply(add2, 3, 4) + q(5, 6);
    printf("%d\\n", r);
    return r != 18;
}
""", ["18"])

    expect_run("未给原型调用 mini 库里的定参与变参函数", "a9", """
int printf(const char *fmt, ...);
int main(void){
    int r = vsum(2, 4, 5) + vadd2(40, 2) + nvoid();
    printf("%d\\n", r);
    return r != 56;
}
""", ["56"])

    # ---------- B. TRVO 文本契约 ----------
    text = open(minio).read().split("\n")
    funcs = [ln for ln in text if ln.startswith("FUNC ")]
    check("TRVO 导出：变参带 v、定参不带",
          "FUNC vsum 1 v" in funcs and "FUNC vadd2 2" in funcs and "FUNC nvoid 0" in funcs,
          "funcs=%r" % funcs)

    # ---------- C. 已知签名的实参个数检查 ----------
    expect_reject("实参多于形参：定义在前", "c1", """
int fix(int a, int b){ return a + b; }
int main(void){ return fix(1, 2, 3); }
""", ["L3: error: too many arguments to function 'fix' (3 > 2)"])

    expect_reject("实参多于形参：原型 + 后定义", "c2", """
int fix(int a, int b);
int main(void){ return fix(1, 2, 3); }
int fix(int a, int b){ return a + b; }
""", ["L3: error: too many arguments to function 'fix' (3 > 2)"])

    expect_reject("实参多于形参：导入函数（puts 定参）", "c3", """
#include <stdio.h>
int main(void){ return puts("a", "b"); }
""", ["too many arguments to function 'puts' (2 > 1)"])

    expect_reject("实参少于形参", "c4", """
int fix(int a, int b, int c);
int main(void){ return fix(1, 2); }
int fix(int a, int b, int c){ return a + b; }
""", ["L3: error: too few arguments to function 'fix' (2 < 3)"])

    s, trv, rc, msg, _ = build("c5", """
int main(int argc, char **argv){
    if(argc > 100) return 0;
    return main();
}
""")
    check("main 无参调用豁免（仅编译）", rc == 0 and os.path.exists(trv),
          "rc=%r %s" % (rc, msg.strip()[:200]))

    s, trv, rc, msg, _ = build("c6", """
int main(void){ return nope(1, 2); }
""")
    check("隐式声明的外部函数不做个数臆测（留给链接期）",
          rc != 0 and "undefined reference to 'nope'" in msg
          and "too many arguments" not in msg, "rc=%r %s" % (rc, msg.strip()[:200]))

    print("trirv_cc 变参调用契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
