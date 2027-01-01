"""TriRV20-MCU：20-trit 嵌入式 MCU Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv20_mcu",
    name="TriRV20-MCU",
    width_family=20,
    xlen_trit=20,
    word_trytes=4,
    nreg=None,
    extension_modules=("TI", "TM", "TT", "T-PACK", "T-LIT", "TC", "M/U", "PMP"),
    privilege_modes=("M", "U"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("nreg（规范未显式给出，待 P0 冻结）", "20-trit 数据通路", "PMP 实现"),
    notes="规范表要求 TI + TM + TT + T-PACK + T-LIT + TC + M/U + PMP；当前无实现；寄存器数未在规范中显式冻结。",
)
