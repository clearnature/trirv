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
    pending_fields=("PMP 未实现", "TF 缺项"),
    notes="现有 VM 覆盖 TriRV40 子集；A 已补齐 11 条（含 AMOMINU/AMOMAXU），FMA 长指令 8 条已实现（ADR-63）；PMP 未实现、TF 仍缺符号注入/min-max/class/moves/unsigned FCVT/fcsr 等；不能声称完整 40G。",
)
