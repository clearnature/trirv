"""TriRV Profile 目标描述（单一真源）。

这里只放“目标事实”：规范名、宽度、寄存器数、扩展模块、特权模式与当前实现状态。
执行引擎、编译器后端和测试矩阵必须消费本描述，不另写第二份 profile 常量。
规范来源：docs/isa/trirv-isa-spec-v1.0.md §12、docs/ADR-61-multitarget-family-architecture.md。
"""
from __future__ import annotations

import re
from dataclasses import dataclass
from typing import Optional, Tuple


_ID_RE = re.compile(r"^tri_rv[0-9]+[a-z0-9_]*$")
_STATUS = {"planned", "partial", "implemented"}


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
        }
