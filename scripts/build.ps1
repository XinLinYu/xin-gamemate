#Requires -Version 7.0
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$cmakeCommand = Get-Command cmake -ErrorAction SilentlyContinue
if ($cmakeCommand) {
    $cmakeExe = $cmakeCommand.Source
} else {
    $vswhereExe = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhereExe)) { throw 'Install Visual Studio 2022 C++ Build Tools and CMake.' }
    $vsRoot = & $vswhereExe -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $vsExit = $LASTEXITCODE
    if ($vsExit -ne 0 -or -not $vsRoot) { throw 'Visual Studio 2022 C++ tools were not found.' }
    $cmakeExe = Join-Path $vsRoot 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
    if (-not (Test-Path -LiteralPath $cmakeExe)) { throw 'Install the C++ CMake tools component or put CMake on PATH.' }
}
& (Join-Path $PSScriptRoot 'prepare-cef.ps1')
Push-Location (Join-Path $projectRoot 'ui')
try {
    npm ci --no-audit --no-fund
    $installExit = $LASTEXITCODE
    if ($installExit -ne 0) { throw "npm ci failed ($installExit)." }
} finally { Pop-Location }
Push-Location $projectRoot
try {
    & $cmakeExe --preset windows-x86
    $configure86Exit = $LASTEXITCODE
    if ($configure86Exit -ne 0) { throw "x86 overlay CMake configure failed ($configure86Exit)." }
    & $cmakeExe --build --preset windows-x86
    $build86Exit = $LASTEXITCODE
    if ($build86Exit -ne 0) { throw "x86 overlay build failed ($build86Exit)." }
    $ctestExe = Join-Path (Split-Path $cmakeExe) 'ctest.exe'
    & $ctestExe --preset windows-x86
    $test86Exit = $LASTEXITCODE
    if ($test86Exit -ne 0) { throw "x86 overlay tests failed ($test86Exit)." }

    & $cmakeExe --preset windows-x64 "-DPOWERSHELL_EXECUTABLE=$(Join-Path $PSHOME 'pwsh.exe')"
    $configureExit = $LASTEXITCODE
    if ($configureExit -ne 0) { throw "CMake configure failed ($configureExit)." }
    & $cmakeExe --build --preset windows-x64
    $buildExit = $LASTEXITCODE
    if ($buildExit -ne 0) { throw "Native build failed ($buildExit)." }
    & $ctestExe --preset windows-x64
    $testExit = $LASTEXITCODE
    if ($testExit -ne 0) { throw "Host policy tests failed ($testExit)." }
} finally { Pop-Location }
Write-Output ("Built: " + (Join-Path $projectRoot 'out/build/windows-x64/app/Release/XinGameMate.exe'))
