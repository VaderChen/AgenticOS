# 以完整套件欄位比對架構、版本與安裝狀態。其他套件也可能依賴這個版本。
BEGIN { RS=""; FS="\n" }
{
    name=arch=version=installed=0
    for (i=1; i<=NF; i++) {
        if ($i=="Package: libc6") name=1
        if ($i=="Architecture: arm64") arch=1
        if ($i=="Version: 2.43-7") version=1
        if ($i=="Status: install ok installed") installed=1
    }
    if (name && arch && version && installed) matches++
}
END { exit matches!=1 }
