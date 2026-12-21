"""模块路径引导（目录重组后统一入口——所有测试在 import trirv_* 前先 import 本模块）。"""
import os as _os
import os
import sys as _sys

_R = _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__)))  # 仓库根
for _d in ("isa", "vm", "float", "libc-musl", "cc", "tools", "wasm", ""):
    _p = _os.path.join(_R, _d)
    if _p not in _sys.path:
        _sys.path.insert(0, _p)


def inner_jobs(default=4):
    """套件内部并行度：门禁 runner 用 TRV_SUITE_JOBS 协调，避免内外层相乘过订阅。"""
    try:
        n = int(_os.environ.get("TRV_SUITE_JOBS", ""))
    except ValueError:
        n = default
    return max(1, n)


# ---------------------------------------------------------------- 草稿与产物目录
# 测试的中间文件、批量管线的产物一律落在仓库根 tmp/（.gitignore 已忽略），不写系统 /tmp：
# /tmp 重启即清，放在那里的东西项目管不住；而且会有多个会话在同一工作树并行跑回归，
# /tmp 下的同名文件会互相覆盖。
import atexit as _atexit
import shutil as _shutil
import threading as _threading
import time as _time

_TMP = _os.path.join(_R, "tmp")

# 系统临时目录不上（tests/test_script_paths.py 的判据）：凡 import 本模块的进程，tempfile 的临时目录钉在仓库
# tmp/sys_tmp/，子进程（宿主编译器、py 参考后端、git …）经环境变量继承——脚本里不带 dir= 的 mkdtemp / mktemp /
# NamedTemporaryFile 从此都落在仓库内。2026-12-21 盘点：受控脚本里这样的调用 187 处，一处一处补 dir= 不现实、
# 也拦不住新写的；钉在一处，静态判据要求「建临时文件的模块必须已钉」。
import tempfile as _tempfile

SYS_TMP = _os.path.join(_TMP, "sys_tmp")
_os.makedirs(SYS_TMP, exist_ok=True)
_tempfile.tempdir = SYS_TMP
if _os.name == "posix":
    _os.environ["TMPDIR"] = SYS_TMP         # Python 与宿主工具链都认它
else:
    _os.environ["TMP"] = _os.environ["TEMP"] = SYS_TMP


def project_tmp(*parts):
    """仓库 tmp/ 下的固定路径（不自动清理）：需要跨运行保留的产物与日志用这个。"""
    p = _os.path.join(_TMP, *parts)
    _os.makedirs(_os.path.dirname(p), exist_ok=True)
    return p


def _stale_run_dir(path, name):
    """run-<pid> 目录能否清扫（它的进程已经不在了）。

    POSIX 用 os.kill(pid, 0) 探测存活。Windows 上 os.kill 对任何信号值都是
    TerminateProcess——信号 0 也不例外——绝不能拿来探测：轻则抛出未预料的异常，
    重则把该 PID 现在所属的进程结束掉。那里退回按修改时间判断：一次回归不过几分钟到
    十几分钟，超过半天没动过的目录视作残留。"""
    if _os.name == "posix":
        try:
            pid = int(name[4:])
        except ValueError:
            return False
        try:
            _os.kill(pid, 0)
        except ProcessLookupError:
            return True
        except OSError:            # 还在（无权限探询）或探测本身出错：一律不删
            return False
        return False
    try:
        return _time.time() - _os.path.getmtime(path) > 6 * 3600
    except OSError:
        return False


_RUN_DIR = None
_RUN_LOCK = _threading.Lock()


def run_dir():
    """本进程专属的草稿目录 tmp/scratch/run-<pid>/，进程正常退出时删除。"""
    global _RUN_DIR
    if _RUN_DIR is None:
        with _RUN_LOCK:
            if _RUN_DIR is not None:
                return _RUN_DIR
            scratch_root = _os.path.join(_TMP, "scratch")
            _os.makedirs(scratch_root, exist_ok=True)
            for name in _os.listdir(scratch_root):     # 被杀掉的运行来不及自清：只清扫确已失效的
                if not name.startswith("run-"):
                    continue
                stale = _os.path.join(scratch_root, name)
                if _stale_run_dir(stale, name):
                    _shutil.rmtree(stale, ignore_errors=True)
            _RUN_DIR = _os.path.join(scratch_root, "run-%d" % _os.getpid())
            _shutil.rmtree(_RUN_DIR, ignore_errors=True)     # PID 复用撞上的旧目录不作数
            _os.makedirs(_RUN_DIR, exist_ok=True)
            _atexit.register(lambda: _shutil.rmtree(_RUN_DIR, ignore_errors=True))
    return _RUN_DIR


def scratch(*parts):
    """本进程草稿目录下的文件路径（父目录按需创建）。测试的中间文件一律从这里取。"""
    p = _os.path.join(run_dir(), *parts)
    _os.makedirs(_os.path.dirname(p), exist_ok=True)
    return p


def run_musl_batch():
    """跑一遍 libc-musl/batch_musl_compile.py，TRVO 产在本进程的草稿目录里。

    返回 (产物目录, CompletedProcess)——要读批量统计输出的套件用后者。"""
    import subprocess
    out = scratch("musl_batch")
    r = subprocess.run([_sys.executable, _os.path.join(_R, "libc-musl", "batch_musl_compile.py"), out],
                       capture_output=True, text=True)
    return out, r


# ---------------------------------------------------------------- 代码段提取
# _blank_noncode：把注释与字符串/字符字面量换成等长空白，只留代码段。门禁用它判定「哪些库单元的代码里
# 真的出现浮点类型名」（tests/cc_float_guard.py、tests/musl_wide_e2e.py）。
# 2026-12-06 之前这里还有一对浮点载体改写助手（float_transport_text / float_transport_copy：给 trirv_cc 列
# 生成 long long 副本），配套 trirv_cc「解析期拒绝独立浮点类型」的初版拦截。用户随后拍板拦截改在语义层
# （TRV-TEMP-FLOAT-GUARD：只拒浮点算术 / 比较 / 真值 / 整浮转换，同类型 9-tryte 载体搬运放行），guest
# libc 的浮点接口单元（libc-musl/musl/ecvt.c 等）由 trirv_cc 原生编译，改写助手连同全部调用点
# 一并删除。
def _blank_noncode(text):
    """把注释与字符串/字符字面量换成等长空白（偏移与行号不变），只留代码段。"""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '/' and i + 1 < n and text[i + 1] == '*':
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(' ' * (j - i)); i = j
        elif c == '/' and i + 1 < n and text[i + 1] == '/':
            j = text.find('\n', i)
            j = n if j < 0 else j
            out.append(' ' * (j - i)); i = j
        elif c == '"' or c == "'":
            q = c; j = i + 1
            while j < n and text[j] != q:
                if text[j] == '\\':
                    j += 1
                j += 1
            j = min(j + 1, n)
            out.append(' ' * (j - i)); i = j
        else:
            out.append(c); i += 1
    return ''.join(out)
