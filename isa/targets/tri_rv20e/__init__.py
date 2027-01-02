"""TriRV20E：20-trit 极小面积 Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv20e",
    name="TriRV20E",
    width_family=20,
    xlen_trit=20,
    word_trytes=4,
    nreg=16,
    extension_modules=("TI-E", "TM", "TT", "T-PACK", "T-LIT", "TC", "M/U"),
    privilege_modes=("M", "U"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("TI-E 16 GPR 编码", "20-trit TI-E/TM/TT/T-PACK/T-LIT/TC/M/U", "20-trit 数据通路"),
    notes="P0-1 D3/D-1（2027-01-02 用户决策）：TriRV20E = nreg=16 + TI-E + TM + TT + T-PACK + T-LIT + TC + M/U；T-PACK/T-LIT/TC 是 ISA 扩展，加回 20E；PMP 同 D1 后置 v2.0；无 PMP 下 U-mode 为逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证；当前代码硬编码 TriRV40/32 GPR，无实现。",
)
