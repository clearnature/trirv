#!/usr/bin/env python3
"""cpp C 移植容量边界套件（0.1.8 D1 动态容器验收）。
合成语料：64/65 成员、64/65 局部、65 形参、256/257 类、64/65 静态、
64/65 虚槽、300 自由函数。期望：Python 接受且 tricpp 产物逐字节恒等
（容量不得静默截断/越界/崩溃）。"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSRC = os.path.join(ROOT, "cpp", "c")


def build():
    out = os.path.join(tempfile.gettempdir(), f"tricpp_cap_{os.getpid()}")
    srcs = sorted(os.path.join(CSRC, f) for f in os.listdir(CSRC)
                  if f.endswith(".c"))
    r = subprocess.run(["gcc", "-std=gnu11", "-O2", "-I", CSRC, "-o", out]
                       + srcs, capture_output=True, text=True, timeout=180)
    if r.returncode != 0:
        print(f"tricpp 构建失败: {r.stderr[:300]}")
        sys.exit(1)
    return out


def cases():
    mem = lambda n: ("class Big { public: Big(){} "
                     + "".join(f"int m{i}; " for i in range(n))
                     + "}; int main(){ Big b; return 0; }")
    loc = lambda n: ("int main(){ "
                     + "".join(f"int v{i}=0; " for i in range(n))
                     + f" return v{n-1}; }}")
    par = lambda n: ("int f(" + ",".join(f"int p{i}" for i in range(n))
                     + f"){{ return p{n-1}; }} int main(){{ return f("
                     + ",".join(str(i) for i in range(n)) + "); }")
    cls = lambda n: ("".join(f"class C{i} {{ public: C{i}(){{}} int v; }}; "
                             for i in range(n))
                     + f"int main(){{ C{n-1} c; return 0; }}")
    sta = lambda n: ("class S { public: "
                     + "".join(f"static int s{i}; " for i in range(n))
                     + "}; "
                     + "".join(f"int S::s{i}={i}; " for i in range(n))
                     + f"int main(){{ return S::s{n-1}; }}")
    vir = lambda n: ("class V { public: V(){} "
                     + "".join(f"virtual int f{i}(){{return {i};}} "
                               for i in range(n))
                     + f"}}; int main(){{ V v; return v.f{n-1}(); }}")
    fn = lambda n: ("".join(f"int g{i}(){{return {i};}} " for i in range(n))
                    + f"int main(){{ return g{n-1}(); }}")
    return [
        ("members_64", mem(64)), ("members_65", mem(65)),
        ("locals_64", loc(64)), ("locals_65", loc(65)),
        ("params_65", par(65)),
        ("classes_256", cls(256)), ("classes_257", cls(257)),
        ("statics_64", sta(64)), ("statics_65", sta(65)),
        ("vslots_64", vir(64)), ("vslots_65", vir(65)),
        ("funcs_300", fn(300)),
    ]


def main():
    binp = build()
    tmp = tempfile.mkdtemp(prefix="cap_")
    ok = fail = 0
    for tag, src in cases():
        cf = os.path.join(tmp, tag + ".cpp")
        pyc = os.path.join(tmp, tag + "_py.c")
        cc_c = os.path.join(tmp, tag + "_c.c")
        open(cf, "w").write(src)
        p = subprocess.run([sys.executable, os.path.join(ROOT, "cpp", "transpiler.py"),
                            cf, pyc], capture_output=True, text=True, timeout=120)
        c = subprocess.run([binp, cf, cc_c], capture_output=True, text=True,
                           timeout=120, errors="replace")
        if p.returncode != 0:
            print(f"  FAIL [{tag}] 原型拒绝: {p.stderr.strip()[:80]}")
            fail += 1
        elif c.returncode != 0:
            print(f"  FAIL [{tag}] tricpp rc={c.returncode}: "
                  f"{c.stderr.strip()[:80]}")
            fail += 1
        elif open(pyc, "rb").read() != open(cc_c, "rb").read():
            print(f"  FAIL [{tag}] 字节差异")
            fail += 1
        else:
            ok += 1
    print(f"cpp cport 容量契约：{ok} PASS / {fail} FAIL")
    sys.exit(1 if fail else 0)


if __name__ == "__main__":
    main()
