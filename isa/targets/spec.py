"""TriRV 目标 Profile 描述（单一真源）。

这里只放“目标事实”：规范名、宽度、寄存器数、扩展模块、特权模式、ABI 字段与当前实现状态。
执行引擎、编译器后端和测试矩阵必须消费本描述，不另写第二份 profile 常量。
规范来源：docs/isa/trirv-isa-spec-v1.0.md §12、docs/ADR-61-multitarget-family-architecture.md。
P1-1：ProfileSpec 为事实主表；WidthFamily / TargetABI / BackendTarget 为同一事实的类型化视图
（以及 40G 已冻结的 ABI/后端字段）；未获 D-1/D-2/D-4 或子 ADR 冻结的字段保留 None，
不得由本模块推测填写。
"""
from __future__ import annotations

import re
from dataclasses import dataclass
from typing import Optional, Tuple


_ID_RE = re.compile(r"^tri_rv[0-9]+[a-z0-9_]*$")
_STATUS = {"planned", "partial", "implemented"}
_STACK_GROWTH = {"up", "down"}


@dataclass(frozen=True)
class WidthFamily:
    """宽度家族事实；mod_x/half_x 由 xlen_trit 派生。"""

    xlen_trit: int
    word_trytes: int
    nreg: int
    nreg_field_trits: Optional[int] = None
    instr_width_trits: Optional[int] = None
    long_instr_width: Optional[int] = None
    imm7_trits: Optional[int] = None
    imm13_trits: Optional[int] = None
    freg_count: Optional[int] = None
    signed_encoding: str = "trit3-complement"

    def __post_init__(self) -> None:
        if self.xlen_trit <= 0 or self.xlen_trit % 5:
            raise ValueError(f"WidthFamily: xlen_trit 必须是 5 的正整数倍: {self.xlen_trit}")
        if self.word_trytes * 5 != self.xlen_trit:
            raise ValueError("WidthFamily: word_trytes*5 必须等于 xlen_trit")
        if self.nreg <= 0:
            raise ValueError("WidthFamily: nreg 必须为正")
        if self.nreg_field_trits is not None:
            if self.nreg_field_trits <= 0:
                raise ValueError("WidthFamily: nreg_field_trits 必须为正")
            if 3 ** self.nreg_field_trits < self.nreg:
                raise ValueError(
                    f"WidthFamily: nreg_field_trits={self.nreg_field_trits} 装不下 nreg={self.nreg}")
        if self.instr_width_trits is not None and self.instr_width_trits <= 0:
            raise ValueError("WidthFamily: instr_width_trits 必须为正")
        if self.long_instr_width is not None and self.long_instr_width <= 0:
            raise ValueError("WidthFamily: long_instr_width 必须为正")
        if (self.instr_width_trits is not None and self.long_instr_width is not None
                and self.long_instr_width < self.instr_width_trits):
            raise ValueError("WidthFamily: long_instr_width 不得小于 instr_width_trits")
        for name, value in (("imm7_trits", self.imm7_trits), ("imm13_trits", self.imm13_trits),
                            ("freg_count", self.freg_count)):
            if value is not None and (value <= 0 or (name != "freg_count" and value > self.xlen_trit)):
                raise ValueError(f"WidthFamily: {name}={value} 非法")
        if self.signed_encoding != "trit3-complement":
            raise ValueError(f"WidthFamily: 未知 signed_encoding={self.signed_encoding!r}")

    @property
    def mod_x(self) -> int:
        return 3 ** self.xlen_trit

    @property
    def half_x(self) -> int:
        return (self.mod_x - 1) // 2

    def as_dict(self) -> dict:
        return {
            "xlen_trit": self.xlen_trit,
            "word_trytes": self.word_trytes,
            "nreg": self.nreg,
            "nreg_field_trits": self.nreg_field_trits,
            "instr_width_trits": self.instr_width_trits,
            "long_instr_width": self.long_instr_width,
            "imm7_trits": self.imm7_trits,
            "imm13_trits": self.imm13_trits,
            "freg_count": self.freg_count,
            "signed_encoding": self.signed_encoding,
            "mod_x": self.mod_x,
            "half_x": self.half_x,
        }


@dataclass(frozen=True)
class TargetABI:
    """目标 ABI 事实；当前只对 40G 冻结，未实现 Profile 由 ProfileSpec.abi=None 表示待定。"""

    char_trytes: int
    int_trytes: int
    ptr_trytes: int
    long_long_trytes: int
    align_trytes: int
    stack_growth: str
    stack_align_trytes: Optional[int]
    vla_align_trytes: int
    arg_regs: Tuple[str, ...]
    ret_regs: Tuple[str, ...]
    syscall_abi: str
    binary_c_mode: str

    def __post_init__(self) -> None:
        for name in ("char_trytes", "int_trytes", "ptr_trytes", "long_long_trytes",
                     "align_trytes", "vla_align_trytes"):
            if getattr(self, name) <= 0:
                raise ValueError(f"TargetABI: {name} 必须为正")
        if self.stack_growth not in _STACK_GROWTH:
            raise ValueError(f"TargetABI: stack_growth 必须是 {sorted(_STACK_GROWTH)} 之一")
        if self.stack_align_trytes is not None and self.stack_align_trytes <= 0:
            raise ValueError("TargetABI: stack_align_trytes 必须为正或 None")
        if not self.arg_regs or len(set(self.arg_regs)) != len(self.arg_regs):
            raise ValueError("TargetABI: arg_regs 必须非空且不重复")
        if not self.ret_regs or len(set(self.ret_regs)) != len(self.ret_regs):
            raise ValueError("TargetABI: ret_regs 必须非空且不重复")
        if not self.syscall_abi:
            raise ValueError("TargetABI: syscall_abi 不能为空")
        if self.binary_c_mode not in ("native", "binary_c"):
            raise ValueError(f"TargetABI: 未知 binary_c_mode={self.binary_c_mode!r}")

    def as_dict(self) -> dict:
        return {
            "char_trytes": self.char_trytes,
            "int_trytes": self.int_trytes,
            "ptr_trytes": self.ptr_trytes,
            "long_long_trytes": self.long_long_trytes,
            "align_trytes": self.align_trytes,
            "stack_growth": self.stack_growth,
            "stack_align_trytes": self.stack_align_trytes,
            "vla_align_trytes": self.vla_align_trytes,
            "arg_regs": list(self.arg_regs),
            "ret_regs": list(self.ret_regs),
            "syscall_abi": self.syscall_abi,
            "binary_c_mode": self.binary_c_mode,
        }


@dataclass(frozen=True)
class BackendTarget:
    """后端选择事实；P2 才消费其 lowering 细节，这里只登记当前绑定。"""

    target_id: str
    backend: Optional[str] = None
    default: bool = False
    vm_target: str = ""
    object_format: str = "TRV1/TRV2"
    codegen: str = "trirv_cc"

    def __post_init__(self) -> None:
        if not self.target_id:
            raise ValueError("BackendTarget: target_id 不能为空")
        if self.backend is not None and not self.backend:
            raise ValueError("BackendTarget: backend 不能为空字符串")
        if not self.object_format or not self.codegen:
            raise ValueError("BackendTarget: object_format/codegen 不能为空")

    def as_dict(self) -> dict:
        return {
            "target_id": self.target_id,
            "backend": self.backend,
            "default": self.default,
            "vm_target": self.vm_target,
            "object_format": self.object_format,
            "codegen": self.codegen,
        }


@dataclass(frozen=True)
class ProfileSpec:
    """一个 TriRV Profile 的规范描述。"""

    id: str
    name: str
    width_family: int
    xlen_trit: int
    word_trytes: int
    nreg: Optional[int]
    extension_modules: Tuple[str, ...]
    privilege_modes: Tuple[str, ...]
    implementation_status: str
    vm_available: bool = False
    pending_fields: Tuple[str, ...] = ()
    notes: str = ""
    nreg_field_trits: Optional[int] = None
    instr_width_trits: Optional[int] = None
    long_instr_width: Optional[int] = None
    imm7_trits: Optional[int] = None
    imm13_trits: Optional[int] = None
    freg_count: Optional[int] = None
    abi: Optional[TargetABI] = None
    backend: Optional[BackendTarget] = None

    def __post_init__(self) -> None:
        if not _ID_RE.match(self.id):
            raise ValueError(f"非法 Profile id: {self.id!r}")
        if not self.name or not self.name.startswith("TriRV"):
            raise ValueError(f"非法 Profile name: {self.name!r}")
        if self.xlen_trit <= 0 or self.xlen_trit % 5:
            raise ValueError(f"{self.id}: xlen_trit 必须是 5 的正整数倍")
        if self.width_family != self.xlen_trit:
            raise ValueError(f"{self.id}: width_family 必须等于 xlen_trit")
        if self.word_trytes * 5 != self.xlen_trit:
            raise ValueError(f"{self.id}: word_trytes*5 必须等于 xlen_trit")
        if self.nreg is not None and self.nreg <= 0:
            raise ValueError(f"{self.id}: nreg 必须为正或 None（未冻结）")
        if not self.extension_modules:
            raise ValueError(f"{self.id}: extension_modules 不能为空")
        if not self.privilege_modes:
            raise ValueError(f"{self.id}: privilege_modes 不能为空")
        if self.implementation_status not in _STATUS:
            raise ValueError(
                f"{self.id}: implementation_status 必须是 {sorted(_STATUS)} 之一")
        if self.vm_available and self.implementation_status == "planned":
            raise ValueError(f"{self.id}: 规划中的 Profile 不能标记 vm_available")
        if self.nreg is not None and self.nreg_field_trits is not None:
            if self.nreg_field_trits <= 0 or 3 ** self.nreg_field_trits < self.nreg:
                raise ValueError(
                    f"{self.id}: nreg_field_trits={self.nreg_field_trits} 装不下 nreg={self.nreg}")
        for name, value in (("instr_width_trits", self.instr_width_trits),
                            ("long_instr_width", self.long_instr_width),
                            ("imm7_trits", self.imm7_trits),
                            ("imm13_trits", self.imm13_trits),
                            ("freg_count", self.freg_count)):
            if value is not None and value <= 0:
                raise ValueError(f"{self.id}: {name} 必须为正或 None")
        if (self.instr_width_trits is not None and self.long_instr_width is not None
                and self.long_instr_width < self.instr_width_trits):
            raise ValueError(f"{self.id}: long_instr_width 不得小于 instr_width_trits")
        if self.abi is not None:
            if self.abi.ptr_trytes != self.word_trytes:
                raise ValueError(f"{self.id}: abi.ptr_trytes 必须等于 word_trytes")
        if self.backend is not None:
            if self.backend.target_id != self.id:
                raise ValueError(f"{self.id}: backend.target_id 必须等于 Profile id")
            if self.backend.default and (self.implementation_status == "planned" or not self.vm_available):
                raise ValueError(f"{self.id}: 只有可运行的已有 Profile 可标记 backend.default")
        if self.implementation_status in ("partial", "implemented") or self.vm_available:
            missing = []
            for name in ("nreg_field_trits", "instr_width_trits", "long_instr_width",
                         "imm7_trits", "imm13_trits", "freg_count"):
                if getattr(self, name) is None:
                    missing.append(name)
            if self.abi is None:
                missing.append("abi")
            if self.backend is None:
                missing.append("backend")
            if missing:
                raise ValueError(f"{self.id}: 可运行 Profile 缺目标字段: {', '.join(missing)}")

    def as_dict(self) -> dict:
        return {
            "id": self.id,
            "name": self.name,
            "width_family": self.width_family,
            "xlen_trit": self.xlen_trit,
            "word_trytes": self.word_trytes,
            "nreg": self.nreg,
            "extension_modules": list(self.extension_modules),
            "privilege_modes": list(self.privilege_modes),
            "implementation_status": self.implementation_status,
            "vm_available": self.vm_available,
            "pending_fields": list(self.pending_fields),
            "notes": self.notes,
            "nreg_field_trits": self.nreg_field_trits,
            "instr_width_trits": self.instr_width_trits,
            "long_instr_width": self.long_instr_width,
            "imm7_trits": self.imm7_trits,
            "imm13_trits": self.imm13_trits,
            "freg_count": self.freg_count,
            "abi": self.abi.as_dict() if self.abi is not None else None,
            "backend": self.backend.as_dict() if self.backend is not None else None,
        }


def width_family_of(profile: ProfileSpec) -> WidthFamily:
    """由 ProfileSpec 派生 WidthFamily（未冻结字段保持 None）。"""
    if not isinstance(profile, ProfileSpec):
        raise ValueError("width_family_of: 需要 ProfileSpec")
    return WidthFamily(
        xlen_trit=profile.xlen_trit,
        word_trytes=profile.word_trytes,
        nreg=profile.nreg if profile.nreg is not None else -1,
        nreg_field_trits=profile.nreg_field_trits,
        instr_width_trits=profile.instr_width_trits,
        long_instr_width=profile.long_instr_width,
        imm7_trits=profile.imm7_trits,
        imm13_trits=profile.imm13_trits,
        freg_count=profile.freg_count,
    )


def target_abi_of(profile: ProfileSpec) -> Optional[TargetABI]:
    """返回 Profile 的已冻结 ABI；未冻结时返回 None。"""
    if not isinstance(profile, ProfileSpec):
        raise ValueError("target_abi_of: 需要 ProfileSpec")
    return profile.abi


def backend_target_of(profile: ProfileSpec) -> Optional[BackendTarget]:
    """返回 Profile 的后端绑定；未实现 Profile 可为 None。"""
    if not isinstance(profile, ProfileSpec):
        raise ValueError("backend_target_of: 需要 ProfileSpec")
    return profile.backend


def validate_profile(profile: ProfileSpec) -> ProfileSpec:
    """显式校验入口：构造器已校验全部字段；这里拒绝非 ProfileSpec。"""
    if not isinstance(profile, ProfileSpec):
        raise ValueError("validate_profile: 需要 ProfileSpec")
    return profile


def validate_registry(profiles) -> tuple:
    """校验 7 Profile 注册表不变量（由 isa.targets 导入时调用）。"""
    ps = tuple(profiles)
    if not ps:
        raise ValueError("validate_registry: Profile 列表为空")
    ids = [p.id for p in ps]
    names = [p.name for p in ps]
    if len(set(ids)) != len(ids):
        raise ValueError("validate_registry: Profile id 重复")
    if len(set(names)) != len(names):
        raise ValueError("validate_registry: Profile 规范名重复")
    defaults = [p for p in ps if p.backend is not None and p.backend.default]
    if len(defaults) != 1:
        raise ValueError(f"validate_registry: 必须恰有 1 个 default target（实得 {len(defaults)}）")
    d = defaults[0]
    if d.implementation_status == "planned" or not d.vm_available:
        raise ValueError("validate_registry: default target 必须可运行（非 planned）")
    for p in ps:
        if p.backend is not None and p.backend.target_id != p.id:
            raise ValueError(f"validate_registry: {p.id} backend.target_id 不一致")
    return ps
