"""TriRV40G：40-trit 自举/裸机宿主基线 Profile（部分实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv40g",
    name="TriRV40G",
    width_family=40,
    xlen_trit=40,
    word_trytes=8,
    nreg=32,
    extension_modules=(
        "TI", "TM", "TA", "TF", "TT", "T-PACK", "T-LIT", "TC",
        "Zicsr", "Zifencei", "M/U", "PMP",
    ),
    privilege_modes=("M", "U"),
    implementation_status="partial",
    vm_available=True,
    pending_fields=("A 缺 AMOMINU/AMOMAXU（当前 9 条 vs 规范表 TA(11)）", "PMP 未实现", "TF 缺项"),
    notes="现有 VM 仅覆盖 TriRV40 子集；A 缺 AMOMINU/AMOMAXU、PMP 未实现、TF 缺项；不能声称完整 40G。",
)
