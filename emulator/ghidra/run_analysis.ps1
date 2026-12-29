param(
    [string]$GhidraDir = "C:\Users\robbie\src\s670\tools\ghidra_12.2_PUBLIC",
    [string]$JavaHome = "C:\Users\robbie\src\s670\tools\jdk-25.0.5+8",
    [string]$ScriptName = "AnalyzeDM5Peripherals.java",
    [string]$SrcProjDir = "",
    [string]$OutDir = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $SrcProjDir) {
    $SrcProjDir = Join-Path $RepoRoot "build\ghidra_v151"
}
$WorkProjDir = Join-Path $RepoRoot "build\ghidra_work"
$ScriptDir = Join-Path $PSScriptRoot "scripts"
if (-not $OutDir) {
    $OutDir = Join-Path $RepoRoot "emulator\docs\generated"
}

if (-not (Test-Path $WorkProjDir)) {
    New-Item -ItemType Directory -Path $WorkProjDir -Force | Out-Null
    Copy-Item -Path (Join-Path $SrcProjDir "DM5v151.gpr") -Destination $WorkProjDir -Force
    Copy-Item -Path (Join-Path $SrcProjDir "DM5v151.rep") -Destination $WorkProjDir -Recurse -Force
}

$GhidraAppData = Join-Path $RepoRoot "build\ghidra_appdata"
$GhidraLocalAppData = Join-Path $RepoRoot "build\ghidra_localappdata"
$GhidraTmp = Join-Path $RepoRoot "build\ghidra_tmp"
$UserTempSubdir = Join-Path $GhidraTmp "$($env:USERNAME)-ghidra"
New-Item -ItemType Directory -Path $OutDir, $GhidraAppData, $GhidraLocalAppData, $GhidraTmp, $UserTempSubdir, `
    (Join-Path $GhidraAppData "ghidra\ghidra_12.2_PUBLIC"), `
    (Join-Path $GhidraAppData ".ghidra\.ghidra_12.2_PUBLIC") -Force | Out-Null

$env:APPDATA = $GhidraAppData
$env:LOCALAPPDATA = $GhidraLocalAppData
$env:TEMP = $GhidraTmp
$env:TMP = $GhidraTmp

$JavaExe = Join-Path $JavaHome "bin\java.exe"
$UtilityJar = Join-Path $GhidraDir "Ghidra\Framework\Utility\lib\Utility.jar"

Write-Host "Running $ScriptName on working copy of DM5v151.gpr..."
& $JavaExe `
    "-Xmx4G" `
    "-XX:ParallelGCThreads=2" `
    "-Djava.awt.headless=true" `
    "-Djava.system.class.loader=ghidra.GhidraClassLoader" `
    "-Djava.io.tmpdir=$GhidraTmp" `
    "-Duser.home=$GhidraAppData" `
    -cp $UtilityJar `
    ghidra.Ghidra ghidra.app.util.headless.AnalyzeHeadless `
    $WorkProjDir "DM5v151" `
    -process "res251.bin" `
    -noanalysis `
    -scriptPath $ScriptDir `
    -postScript $ScriptName $OutDir `
    -max-cpu 4

if ($LASTEXITCODE -ne 0) {
    throw "Ghidra headless failed with exit code $LASTEXITCODE"
}
Write-Host "Done. Outputs in $OutDir"
