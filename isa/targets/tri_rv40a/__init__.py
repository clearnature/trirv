"""TriRV40A：40-trit 类 Unix/虚拟化 Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv40a",
    name="TriRV40A",
    width_family=40,
    xlen_trit=40,
    word_trytes=8,
    nreg=32,
    extension_modules=(
        "TI", "TM", "TA", "TF", "TT", "T-PACK", "T-LIT", "TC",
        "Zicsr", "Zifencei", "M/U", "PMP",
        "HS/VS/VU/H", "SvT26", "SvT32", "SvT38", "64 PMP", "Smepmp",
        "ACLINT", "Sstc", "AIA", "Smstateen", "Zicntr", "Zihpm",
        "Sscofpmf", "Sdext", "Sdtrig", "SBI", "TB", "TF-full",
    ),
    privilege_modes=("M", "U", "S", "H", "VS", "VU"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("PMP/Smepmp 数量与权限", "TF-full 缺项", "S/H/Sv* 实现", "TB 定义"),
    notes="P0-1（2027-01-02 用户批复）：承接 40G 的 PMP/Smepmp 与 TF-full（FSGNJ*/FMIN/FMAX/FCLASS/FMV*/无符号 FCVT/fcsr/fflags/frm），归 v2.0；规范表为 TriRV40G + 完整特权 + Sv* + PMP/Smepmp + AIA/Sstc + TB；当前 M/U-only，不实现。",
)
