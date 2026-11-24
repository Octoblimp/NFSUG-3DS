# Headless Ghidra decompile by symbol name (DecompileNames.java), the way
# ghidra_decomp.ps1 does it by address: no analyzeHeadless.bat, no cmd.exe.
#   ghidra_names.ps1 -Names "AddStatOption__12UIWidgetMenuP12FEStatWidget;__12UIWidgetMenu" -Out <file>
# A name matches exactly first, else every symbol containing it is taken.
param(
    [string]$Names,
    [string]$Out,
    [string]$Program = "Speed.elf",
    [string]$Project = ""
)
if (-not $Project) { $Project = if ($Program -like "*PS.elf") { "NFSUGPS" } else { "NFSUG" } }
$dev = Split-Path (Split-Path (Split-Path $PSScriptRoot))
$gh = Join-Path $dev "ghidra"
$env:DECOMPILE_NAMES = $Names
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
    "-scriptPath", "$dev\NFSUG-3DS\tools\ghidra_scripts", "-postScript", "DecompileNames.java")
Push-Location $gh
try {
    & java @vm @args2 2>&1 | Select-String -Pattern "ERROR|Exception|REPORT: Exec|Wrote" | Select-Object -Last 20
} finally {
    Pop-Location
}
