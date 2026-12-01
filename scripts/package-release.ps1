#Requires -Version 7.0
param(
    [string]$BuildDirectory = 'out/build/windows-x64',
    [string]$OutputDirectory = 'out/packages',
    [string]$IsccPath,
    [switch]$SkipInstaller
)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$buildRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $BuildDirectory))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
$releaseDir = Join-Path $buildRoot 'app/Release'

if (-not (Test-Path -LiteralPath (Join-Path $releaseDir 'XinGameMate.exe'))) {
    throw "Release build not found in $releaseDir. Run scripts/build.ps1 first."
}

# Read canonical version from native/policy.h
$policyText = Get-Content -LiteralPath (Join-Path $projectRoot 'native/policy.h') -Raw
if ($policyText -notmatch 'kVersion\[\]\s*=\s*"([^"]+)"') {
    throw 'Could not parse kVersion from native/policy.h.'
}
$version = $Matches[1]

# Verify required runtime files and licenses exist
$requiredFiles = @(
    'XinGameMate.exe',
    'XinGameMate.dll',
    'XinGameMate.Overlay.dll',
    'XinGameMate.Overlay.x86.dll',
    'XinGameMate.OverlayHelper.x86.exe',
    'XinGameMate.Vulkan.json',
    'libcef.dll',
    'chrome_elf.dll',
    'icudtl.dat',
    'resources.pak',
    'ui/index.html',
    'licenses/CEF.txt',
    'licenses/Chromium-CREDITS.html',
    'licenses/MinHook.txt',
    'licenses/Vulkan-Headers.txt',
    'licenses/ImGui.txt',
    'licenses/react.txt',
    'licenses/lucide-react.txt'
)
foreach ($rel in $requiredFiles) {
    $full = Join-Path $releaseDir $rel
    if (-not (Test-Path -LiteralPath $full)) {
        throw "Required release artifact missing: $full"
    }
}

# Verify binary version metadata on shipped executables/DLLs
$exeVer = (Get-Item -LiteralPath (Join-Path $releaseDir 'XinGameMate.exe')).VersionInfo
$dllVer = (Get-Item -LiteralPath (Join-Path $releaseDir 'XinGameMate.dll')).VersionInfo
$ovlVer = (Get-Item -LiteralPath (Join-Path $releaseDir 'XinGameMate.Overlay.dll')).VersionInfo
$ovl86Ver = (Get-Item -LiteralPath (Join-Path $releaseDir 'XinGameMate.Overlay.x86.dll')).VersionInfo
$hlp86Ver = (Get-Item -LiteralPath (Join-Path $releaseDir 'XinGameMate.OverlayHelper.x86.exe')).VersionInfo
foreach ($pair in @(
    @{ Name = 'XinGameMate.exe'; Info = $exeVer },
    @{ Name = 'XinGameMate.dll'; Info = $dllVer },
    @{ Name = 'XinGameMate.Overlay.dll'; Info = $ovlVer },
    @{ Name = 'XinGameMate.Overlay.x86.dll'; Info = $ovl86Ver },
    @{ Name = 'XinGameMate.OverlayHelper.x86.exe'; Info = $hlp86Ver }
)) {
    if ($pair.Info.ProductName -ne 'Xin GameMate' -or $pair.Info.ProductVersion -ne $version -or $pair.Info.CompanyName -ne 'Xinlindeyu') {
        throw "$($pair.Name) version metadata mismatch: Product='$($pair.Info.ProductName)', Version='$($pair.Info.ProductVersion)', Company='$($pair.Info.CompanyName)'"
    }
}

# Prepare clean staging directory (excluding linker .lib/.exp/.pdb artifacts)
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null
$stagingDir = Join-Path $outputRoot 'staging'
if (Test-Path -LiteralPath $stagingDir) {
    Remove-Item -LiteralPath $stagingDir -Recurse -Force
}
New-Item -ItemType Directory -Path $stagingDir -Force | Out-Null

$excludedExtensions = @('.lib', '.exp', '.pdb', '.ilk', '.obj')
$stagedFiles = Get-ChildItem -LiteralPath $releaseDir -Recurse -File | Where-Object {
    $_.Extension.ToLowerInvariant() -notin $excludedExtensions
}
foreach ($file in $stagedFiles) {
    $relative = [IO.Path]::GetRelativePath($releaseDir, $file.FullName)
    $dest = Join-Path $stagingDir $relative
    $destDir = Split-Path -Parent $dest
    if (-not (Test-Path -LiteralPath $destDir)) {
        New-Item -ItemType Directory -Path $destDir -Force | Out-Null
    }
    Copy-Item -LiteralPath $file.FullName -Destination $dest
}

# Ensure ChineseSimplified.isl has a UTF-8 BOM so Inno Setup 6 parses all CJK glyphs reliably
$islPath = Join-Path $projectRoot 'installer/ChineseSimplified.isl'
$islBytes = [IO.File]::ReadAllBytes($islPath)
if ($islBytes.Length -lt 3 -or $islBytes[0] -ne 0xEF -or $islBytes[1] -ne 0xBB -or $islBytes[2] -ne 0xBF) {
    $islText = [Text.Encoding]::UTF8.GetString($islBytes)
    $utf8Bom = [Text.UTF8Encoding]::new($true)
    [IO.File]::WriteAllText($islPath, $islText, $utf8Bom)
}

$stagedSummary = Get-ChildItem -LiteralPath $stagingDir -Recurse -File | Measure-Object -Property Length -Sum
Write-Output ("Staged {0} runtime files ({1:N2} MB uncompressed)" -f $stagedSummary.Count, ($stagedSummary.Sum / 1MB))

# 1. Build Portable ZIP
$portableName = "XinGameMate-$version-portable-x64.zip"
$portablePath = Join-Path $outputRoot $portableName
if (Test-Path -LiteralPath $portablePath) { Remove-Item -LiteralPath $portablePath -Force }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($stagingDir, $portablePath, [IO.Compression.CompressionLevel]::Optimal, $false)
$portableInfo = Get-Item -LiteralPath $portablePath
Write-Output ("Built portable ZIP: {0} ({1:N2} MB)" -f $portablePath, ($portableInfo.Length / 1MB))

# 2. Build Inno Setup User-Scope Installer
$setupName = "XinGameMate-Setup-$version-x64.exe"
$setupPath = Join-Path $outputRoot $setupName
if (-not $SkipInstaller) {
    if (-not $IsccPath) {
        $cmd = Get-Command iscc -ErrorAction SilentlyContinue
        if ($cmd) {
            $IsccPath = $cmd.Source
        } else {
            foreach ($candidate in @(
                (Join-Path $env:LOCALAPPDATA 'Programs/Inno Setup 6/ISCC.exe'),
                (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6/ISCC.exe'),
                (Join-Path $env:ProgramFiles 'Inno Setup 6/ISCC.exe')
            )) {
                if (Test-Path -LiteralPath $candidate) { $IsccPath = $candidate; break }
            }
        }
    }
    if (-not $IsccPath -or -not (Test-Path -LiteralPath $IsccPath)) {
        throw 'Inno Setup 6 (ISCC.exe) not found. Install JRSoftware.InnoSetup or pass -IsccPath.'
    }
    if (Test-Path -LiteralPath $setupPath) { Remove-Item -LiteralPath $setupPath -Force }
    $issPath = Join-Path $projectRoot 'installer/XinGameMate.iss'
    & $IsccPath '/Qp' "/DMyAppVersion=$version" "/DMySourceDir=$stagingDir" "/DMyOutputDir=$outputRoot" "/DMyOutputBaseFilename=XinGameMate-Setup-$version-x64" $issPath
    $isccExit = $LASTEXITCODE
    if ($isccExit -ne 0 -or -not (Test-Path -LiteralPath $setupPath)) {
        throw "ISCC compilation failed (exit=$isccExit)."
    }
    $setupInfo = Get-Item -LiteralPath $setupPath
    Write-Output ("Built installer: {0} ({1:N2} MB)" -f $setupPath, ($setupInfo.Length / 1MB))
}

# 3. Generate SHA256SUMS.txt & release-manifest.json
$artifacts = @()
if (-not $SkipInstaller -and (Test-Path -LiteralPath $setupPath)) { $artifacts += (Get-Item -LiteralPath $setupPath) }
$artifacts += (Get-Item -LiteralPath $portablePath)

$sumLines = @()
$manifestItems = @()
foreach ($art in $artifacts) {
    $hash = (Get-FileHash -LiteralPath $art.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $sumLines += "$hash *$($art.Name)"
    $manifestItems += [ordered]@{
        name   = $art.Name
        bytes  = $art.Length
        sha256 = $hash
    }
}
$sumsPath = Join-Path $outputRoot 'SHA256SUMS.txt'
[IO.File]::WriteAllText($sumsPath, ($sumLines -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))

$manifestPath = Join-Path $outputRoot 'release-manifest.json'
$manifest = [ordered]@{
    product           = 'Xin GameMate'
    publisher         = 'Xinlindeyu'
    version           = $version
    builtAtUtc        = [DateTime]::UtcNow.ToString('o')
    stagedFileCount   = $stagedSummary.Count
    stagedBytes       = $stagedSummary.Sum
    signed            = $false
    smartScreenNotice = '未附商业代码签名证书，Windows 11 首次运行可能触发 SmartScreen 提示，需核对 SHA256SUMS.txt 后选择「更多信息 → 仍要运行」。'
    artifacts         = $manifestItems
}
$manifest | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $manifestPath -Encoding UTF8

# Clean up staging folder so out/packages stays clean
Remove-Item -LiteralPath $stagingDir -Recurse -Force
Write-Output ("Release packaging complete: {0}" -f $sumsPath)
