# Headless Ghidra without analyzeHeadless.bat (no cmd.exe): runs the launcher
# class directly with launch.properties' VM args.
#   ghidra_decomp.ps1 -Addrs "0x8011d02c,0x802016e8" -Out <file> [-Program Speed.elf]
param(
    [string]$Addrs = "",
    [string]$Asm = "",
    [string]$Xrefs = "",
    [string]$Out,
    [string]$Program = "Speed.elf",
    # The Ghidra project the program lives in. "NFSUG" holds the stock
    # Speed.elf; "NFSUGPS" holds SpeedPS.elf, gekko_patch.py's copy, which is
    # the one to use on any function with paired-singles in it -- Ghidra's
    # stock PowerPC decoder turns those into halt_baddata().
    [string]$Project = ""
)
if (-not $Project) { $Project = if ($Program -like "*PS.elf") { "NFSUGPS" } else { "NFSUG" } }
# tools\re -> tools -> NFSUG-3DS -> the folder holding ghidra\ and GhidraProjects\
$dev = Split-Path (Split-Path (Split-Path $PSScriptRoot))
$gh = Join-Path $dev "ghidra"
$env:DECOMPILE_ADDRS = $Addrs
$env:DECOMPILE_ASM = $Asm
$env:DECOMPILE_XREFS = $Xrefs
$env:DECOMPILE_OUT = $Out
$cp = Join-Path $gh "Ghidra\Framework\Utility\lib\Utility.jar"
$vm = @(
    "-Djava.system.class.loader=ghidra.GhidraClassLoader",
    "-Dfile.encoding=UTF8", "-Duser.country=US", "-Duser.language=en", "-Duser.variant=",
    "-Dsun.java2d.opengl=false", "-Dsun.java2d.d3d=false", "-Dlog4j.skipJansi=true",
    "-Xshare:off", "--enable-native-access=ALL-UNNAMED", "-Xmx4G",
    "-Djava.awt.headless=true", "-Duser.home=$env:USERPROFILE"
)
$args2 = @("-cp", $cp, "ghidra.Ghidra", "ghidra.app.util.headless.AnalyzeHeadless",
    (Join-Path $dev "GhidraProjects"), $Project, "-process", $Program, "-noanalysis", "-readOnly",
    "-scriptPath", "$dev\NFSUG-3DS\tools\ghidra_scripts", "-postScript", "DecompileAddrs.java")
Push-Location $gh
try {
    # -Last, not -First: -First stops the pipeline once it has its lines,
    # which kills Ghidra mid-run on a long address list and leaves -Out empty.
    & java @vm @args2 2>&1 | Select-String -Pattern "ERROR|Exception|SCRIPT|REPORT" | Select-Object -Last 30
} finally {
    Pop-Location
}
