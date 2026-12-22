#!/usr/bin/env python3
"""C++ 前端声明子集边界审计（2026-11-30，0.1.37 后审计）。

对 14 个未声明支持的构造做最小探针，确认前端是「明确拒绝」还是
「静默接受」。实测：全部明确拒绝（ParseError，或 auto 局部变量的
SemaError E0），无静默过收；唯一改进项是诊断措辞偏通用。

报告工具，不入硬门禁。退出码 0 表示探针完成（不表示全部支持）。
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import _bootstrap  # noqa: E402
from _build_cache import build_cport  # noqa: E402

_PATH_BOOTSTRAP_ = 1
import os as _os, sys as _sys
_R = _os.path.abspath(_os.path.join(_os.path.dirname(__file__), ".."))
for _d in ("isa", "vm", "float", "cc", "tools", "wasm", "debugger"):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)

CASES = {
    "switch": "int main(){int x=1; switch(x){case 1:return 7; default:return 0;}}",
    "enum": "enum E{A=1,B=2}; int main(){return (int)B;}",
    "global_array": "int g[3]; int main(){g[0]=1; return g[0];}",
    "local_array": "int main(){int a[3]; a[0]=1; return a[0];}",
    "fn_full_spec": "template<typename T> T f(T x){return x;}\n"
                    "template<> int f<int>(int x){return x+1;}\n"
                    "int main(){return f<int>(1);}",
    "class_partial_spec": "template<typename T> struct S{int v;};\n"
                          "template<typename T> struct S<T*>{int w;};\n"
                          "int main(){S<int*> s; s.w=1; return s.w;}",
    "non_type_param": "template<int N> struct A{int v;};\n"
                      "int main(){A<3> a; a.v=1; return a.v;}",
    "variadic": "template<typename... T> int f(T... x){return 0;}\n"
                "int main(){return f(1,2);}",
    "constexpr": "constexpr int f(int x){return x+1;}\n"
                 "int main(){return f(1);}",
    "lambda": "int main(){auto f=[](int x){return x+1;}; return f(1);}",
    "decltype": "int main(){int x=1; decltype(x) y=2; return y;}",
    "auto_local": "int main(){auto x=1; return x;}",
    "template_recursion": "template<int N> struct F{enum{v=N*F<N-1>::v};};\n"
                          "template<> struct F<0>{enum{v=1};};\n"
                          "int main(){return F<3>::v;}",
    "explicit_instantiation": "template<typename T> T f(T x){return x;}\n"
                              "template int f<int>(int);\n"
                              "int main(){return f<int>(1);}",
}


def main():
    out = _bootstrap.project_tmp("audit_cpp_subset")
    os.makedirs(out, exist_ok=True)
    tricpp = build_cport()
    accepted = 0
    for name, src in CASES.items():
        cf = os.path.join(out, name + ".cpp")
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        p = subprocess.run(
            [tricpp, os.path.relpath(cf, ROOT),
             os.path.relpath(os.path.join(out, name + ".c"), ROOT)],
            capture_output=True, text=True, cwd=ROOT, timeout=120,
            env=dict(os.environ, TRV_CPP_IR="0"))
        if p.returncode == 0:
            accepted += 1
            tag = "ACCEPT"
        else:
            tag = "REJECT"
        first = (p.stderr.strip().splitlines() or [""])[0][:140]
        print(f"{name:22s} {tag}  {first}")
    print(f"\n子集边界：{len(CASES) - accepted}/{len(CASES)} 明确拒绝，"
          f"{accepted} 静默接受")
    return 0


if __name__ == "__main__":
    sys.exit(main())
