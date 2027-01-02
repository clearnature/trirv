"""TriRV 目标 Profile 注册表（7 个规范 Profile 的单一入口）。"""
from __future__ import annotations

from .spec import (
    BackendTarget,
    ProfileSpec,
    TargetABI,
    WidthFamily,
    backend_target_of,
    target_abi_of,
    validate_profile,
    validate_registry,
    width_family_of,
)

from .tri_rv20e import PROFILE as _TRI_RV20E
from .tri_rv20_mcu import PROFILE as _TRI_RV20_MCU
from .tri_rv40g import PROFILE as _TRI_RV40G
from .tri_rv40a import PROFILE as _TRI_RV40A
from .tri_rv80 import PROFILE as _TRI_RV80
from .tri_rv320v import PROFILE as _TRI_RV320V
from .tri_rv640v import PROFILE as _TRI_RV640V


TARGET_IDS = (
    "tri_rv20e",
    "tri_rv20_mcu",
    "tri_rv40g",
    "tri_rv40a",
    "tri_rv80",
    "tri_rv320v",
    "tri_rv640v",
)

PROFILES = {
    "tri_rv20e": _TRI_RV20E,
    "tri_rv20_mcu": _TRI_RV20_MCU,
    "tri_rv40g": _TRI_RV40G,
    "tri_rv40a": _TRI_RV40A,
    "tri_rv80": _TRI_RV80,
    "tri_rv320v": _TRI_RV320V,
    "tri_rv640v": _TRI_RV640V,
}


class UnknownProfileError(KeyError):
    """未知 Profile ID/名称。"""


if tuple(PROFILES) != TARGET_IDS:
    raise RuntimeError("isa.targets: PROFILES 顺序/集合必须与 TARGET_IDS 一致")
if set(PROFILES) != set(TARGET_IDS) or len(PROFILES) != 7:
    raise RuntimeError("isa.targets: 必须恰好登记 7 个 Profile")

_BY_NAME = {p.name: p for p in PROFILES.values()}
if len(_BY_NAME) != len(PROFILES):
    raise RuntimeError("isa.targets: Profile 规范名重复")
validate_registry(PROFILES.values())


def list_profiles():
    """按规范顺序返回 7 个 ProfileSpec。"""
    return tuple(PROFILES[i] for i in TARGET_IDS)


def get_profile(target):
    """按稳定 ID 或规范名（大小写敏感）取 ProfileSpec；未实现项不在这里拒绝。"""
    if isinstance(target, ProfileSpec):
        if target.id not in PROFILES:
            raise UnknownProfileError(f"未知 TriRV Profile: {target.id!r}")
        return target
    if target in PROFILES:
        return PROFILES[target]
    if target in _BY_NAME:
        return _BY_NAME[target]
    known = ", ".join(f"{i}({PROFILES[i].name})" for i in TARGET_IDS)
    raise UnknownProfileError(f"未知 TriRV Profile: {target!r}; 已知: {known}")


__all__ = [
    "BackendTarget",
    "ProfileSpec",
    "PROFILES",
    "TARGET_IDS",
    "TargetABI",
    "UnknownProfileError",
    "WidthFamily",
    "backend_target_of",
    "get_profile",
    "list_profiles",
    "target_abi_of",
    "validate_profile",
    "validate_registry",
    "width_family_of",
]
