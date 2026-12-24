#!/usr/bin/env python3
"""W4.1d A 轨：双轨锁的冻结 golden（对象层）oracle —— legacy 退役的前置改绑（2026-12-24）。

现状：hir_dual / cpp_ir_dual / hir_general_c 的判据是「模式 0（旧路径）与模式 1（IR 路径）产物逐字节相同」。
legacy 一删，模式 0 就没了，「两轨相同」失去参照。改绑：在「mode0 ≡ mode1 对全部输入成立」的最后一笔，
把每个 dual 输入的 mode 1 产物 SHA-256 冻结进 tests/golden/<name>.json：
    { key: {"src": 输入源 sha16（inline 源码文本 / 文件字节）, "out": mode1 产物 sha256（rc≠0 时 "", "rc": 退出码} }
之后判据 = 「mode 1 产物 sha == golden」——与模式 0 是否还存在无关。

  记录（bless，只在两轨逐字节相同成立时用）：TRV_GOLDEN_RECORD=1 python3 tests/<suite>.py
  校验：缺条目（防真空）/ 源 sha 变 / 退出码变 / 产物 sha 变 → 红。
  --red 自证：selftest() 取一条 golden，把 out 改 1 nibble → 必红；原样 → 必绿（走同一个比较函数）。
"""
import hashlib
import json
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GDIR = os.path.join(ROOT, "tests", "golden")


def _src_sha(src):
    b = src if isinstance(src, bytes) else src.encode("utf-8")
    return hashlib.sha256(b).hexdigest()[:16]


def _out_sha(out):
    return hashlib.sha256(out).hexdigest() if out is not None else ""


class Golden:
    def __init__(self, fname):
        self.fname = fname
        self.path = os.path.join(GDIR, fname)
        self.recording = os.environ.get("TRV_GOLDEN_RECORD") == "1"
        self.data = {}
        if os.path.exists(self.path):
            with open(self.path, encoding="utf-8") as fp:
                self.data = json.load(fp)
        self.new = {}
        self.n = 0
        self.ok_n = 0
        self.bad = []          # [(key, why)]
        self.missing = []      # [key]
        self._bad_seen = set()

    def _cmp(self, e, g):
        if g is None:
            return False, "缺 golden 条目（先 TRV_GOLDEN_RECORD=1 冻结）"
        if g.get("src") != e["src"]:
            return False, "输入源 sha 变了（%s vs golden %s；有意改输入 → TRV_GOLDEN_RECORD=1 重冻）" % (e["src"], g.get("src"))
        if g.get("rc") != e["rc"]:
            return False, "退出码不同（%r vs golden %r）" % (e["rc"], g.get("rc"))
        if g.get("out") != e["out"]:
            return False, "mode1 产物与 golden 不一致（sha %s vs %s）" % (e["out"][:16], str(g.get("out"))[:16])
        return True, ""

    def check(self, key, src, out, rc=0):
        """登记/校验一条：key 唯一；src=输入源（str/bytes）；out=mode1 产物 bytes（rc≠0 传 None）。返回 (ok, why)。"""
        e = {"src": _src_sha(src), "out": _out_sha(out) if rc == 0 else "", "rc": int(rc)}
        self.n += 1
        if self.recording:
            if key in self.new:
                self.bad.append((key, "记录模式重复 key"))
                return False, "重复 key"
            self.new[key] = e
            self.ok_n += 1
            return True, ""
        if key in self._bad_seen:
            return False, "重复 key"
        ok, why = self._cmp(e, self.data.get(key))
        if ok:
            self.ok_n += 1
        else:
            self._bad_seen.add(key)
            self.bad.append((key, why))
            if self.data.get(key) is None:
                self.missing.append(key)
        return ok, why

    def selftest(self, emit):
        """能红自证：取一条有产物的 golden，改 1 个 nibble → 必红；原样 → 必绿（同一个 _cmp 函数）。"""
        table = self.new if self.recording else self.data
        key = None
        for k in sorted(table):
            if table[k].get("out"):
                key = k
                break
        if key is None:
            emit("G golden %s 能红自证（改一字节必红）" % self.fname, False, "表为空或无产物条目")
            return
        g = dict(table[key])
        good, _ = self._cmp(g, g)
        flip = dict(g, out=("0" if g["out"][0] != "0" else "1") + g["out"][1:])
        bad, why = self._cmp(flip, g)
        emit("G golden %s 能红自证（改一个 nibble 必红：%s）" % (self.fname, key), good and not bad,
             "good=%r bad=%r %s" % (good, bad, why))

    def report(self, emit):
        """汇总行（1 条）+ 失败逐条。recording 模式下只报登记条数。"""
        if self.recording:
            emit("G golden %s 记录模式：登记 %d 条（TRV_GOLDEN_RECORD=1）" % (self.fname, len(self.new)), True)
        else:
            for k, why in self.bad[:12]:
                emit("G golden %s %s" % (self.fname, k), False, why)
            more = len(self.bad) - 12
            emit("G golden %s：%d 条全匹配（校验 %d / 缺失 %d / 不一致 %d%s）"
                 % (self.fname, self.ok_n, self.n, len(self.missing), len(self.bad) - len(self.missing),
                    "，另有 %d 条未列" % more if more > 0 else ""),
                 self.ok_n == self.n and not self.missing and not self.bad and self.n > 0)
        self.selftest(emit)

    def save(self):
        """只在记录模式写回（排序、紧凑、尾换行）；非记录模式绝不写。"""
        if not self.recording:
            return False
        os.makedirs(GDIR, exist_ok=True)
        with open(self.path, "w", encoding="utf-8") as fp:
            json.dump(self.new, fp, ensure_ascii=False, sort_keys=True, indent=0)
            fp.write("\n")
        return True
