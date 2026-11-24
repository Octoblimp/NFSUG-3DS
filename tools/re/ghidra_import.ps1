# Headless Ghidra import + auto-analysis of a program into a project (TASKS.md #12),
# without analyzeHeadless.bat (no cmd.exe): same launcher pattern as ghidra_decomp.ps1.
#   ghidra_import.ps1 -Project NFSUG   -File "Gamecube Files\Speed.elf"
#   ghidra_import.ps1 -Project NFSUGPS -File "Gamecube Files\SpeedPS.elf"
#   ghidra_import.ps1 -Project NFSUG   -File "PC Files\Speed.exe"     (PC formats only)
# The GameCube ELFs go in as PowerPC:BE:32:default (no Gekko language is installed;
# SpeedPS.elf is gekko_patch.py's paired-single-free copy for decompiling).
param(
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$File,
    [string]$Processor = "",
    [string]$Log = "",
    # Java heap. 6G ran the machine out of *native* memory on Speed.exe (2026-11-12:
    # "Native memory allocation (malloc) failed ... Chunk::new"), so the PC exe goes in at 4G.
    [string]$Heap = "6G"
)
$root = Split-Path (Split-Path $PSScriptRoot)          # NFSUG-3DS
$dev = Split-Path $root                                 # the folder holding ghidra\ and GhidraProjects\
$gh = Join-Path $dev "ghidra"
$full = if ([System.IO.Path]::IsPathRooted($File)) { $File } else { Join-Path $root $File }
if (-not $Processor -and $full -like "*.elf") { $Processor = "PowerPC:BE:32:default" }
$cp = Join-Path $gh "Ghidra\Framework\Utility\lib\Utility.jar"
$vm = @(
    "-Djava.system.class.loader=ghidra.GhidraClassLoader",
    "-Dfile.encoding=UTF8", "-Duser.country=US", "-Duser.language=en", "-Duser.variant=",
    "-Dsun.java2d.opengl=false", "-Dsun.java2d.d3d=false", "-Dlog4j.skipJansi=true",
    "-Xshare:off", "--enable-native-access=ALL-UNNAMED", "-Xmx$Heap",
    "-Djava.awt.headless=true", "-Duser.home=$env:USERPROFILE"
)
$a = @("-cp", $cp, "ghidra.Ghidra", "ghidra.app.util.headless.AnalyzeHeadless",
    (Join-Path $dev "GhidraProjects"), $Project, "-import", $full, "-overwrite",
    "-analysisTimeoutPerFile", "7200")
if ($Processor) { $a += @("-processor", $Processor) }
Push-Location $gh
try {
    if ($Log) { & java @vm @a *> $Log } else { & java @vm @a 2>&1 | Select-String -Pattern "ERROR|Exception|REPORT|Import succeeded|Analysis" | Select-Object -Last 30 }
} finally {
    Pop-Location
}
