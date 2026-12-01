#Requires -Version 7.0
param(
    [string]$PackageDirectory = 'out/packages',
    [string]$OutputDirectory = ('out/verification/module12-installer-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$pkgRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $PackageDirectory))
$outputRoot = [IO.Path]::GetFullPath((Join-Path $projectRoot $OutputDirectory))
New-Item -ItemType Directory -Path $outputRoot -Force | Out-Null

$manifest = Get-Content -LiteralPath (Join-Path $pkgRoot 'release-manifest.json') -Raw | ConvertFrom-Json
$version = $manifest.version
$setupExe = Join-Path $pkgRoot "XinGameMate-Setup-$version-x64.exe"
$portableZip = Join-Path $pkgRoot "XinGameMate-$version-portable-x64.zip"
$sumsFile = Join-Path $pkgRoot 'SHA256SUMS.txt'
foreach ($f in @($setupExe, $portableZip, $sumsFile)) {
    if (-not (Test-Path -LiteralPath $f)) { throw "Missing release package artifact: $f" }
}

# Snapshot real user data, real HKCU Vulkan LoaderSettings, real Uninstall key & Start Menu BEFORE testing (zero-contamination guard!)
$realDataDir = Join-Path $env:LOCALAPPDATA 'XinGameMate'
$realDbMeta = if (Test-Path -LiteralPath (Join-Path $realDataDir 'library.sqlite3')) {
    $item = Get-Item -LiteralPath (Join-Path $realDataDir 'library.sqlite3')
    "$($item.Length)|$($item.LastWriteTimeUtc.Ticks)"
} else { 'ABSENT' }
$realVkReg = @(Get-ItemProperty -Path 'HKCU:\SOFTWARE\Khronos\Vulkan\LoaderSettings' -ErrorAction SilentlyContinue |
    ForEach-Object { $_.PSObject.Properties | Where-Object { $_.Name -notlike 'PS*' } | ForEach-Object { "$($_.Name)=$($_.Value)" } }) -join ';'
$uninstKey = 'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{B48C2E6F-9A7D-4C2B-8E5A-3F1D6C90A7E2}_is1'
$realUninstReg = if (Test-Path -LiteralPath $uninstKey) {
    @(Get-ItemProperty -LiteralPath $uninstKey |
        ForEach-Object { $_.PSObject.Properties | Where-Object { $_.Name -notlike 'PS*' } | Sort-Object Name | ForEach-Object { "$($_.Name)=$($_.Value)" } }) -join ';'
} else { 'ABSENT' }
$startMenuPath = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Xin GameMate.lnk'
$realStartMenu = if (Test-Path -LiteralPath $startMenuPath) {
    $smItem = Get-Item -LiteralPath $startMenuPath
    "$($smItem.Length)|$($smItem.LastWriteTimeUtc.Ticks)"
} else { 'ABSENT' }

$checks = @()
function Assert-Check([string]$Name, [bool]$Condition) {
    if (-not $Condition) { throw "INSTALLER CHECK FAILED: $Name" }
    $script:checks += $Name
    Write-Output "PASS $Name"
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace GameMateInstallVerify {
    public static class Win32 {
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        public static extern uint RegisterWindowMessageW(string lpString);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        public static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string cls, IntPtr title);
        [DllImport("user32.dll")]
        public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
        [DllImport("user32.dll")]
        public static extern bool PostMessageW(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
    }
}
'@

function Send-GracefulQuitToPid([int]$TargetPid) {
    $msg = [GameMateInstallVerify.Win32]::RegisterWindowMessageW('XinGameMate.GracefulQuit')
    $hwnd = [IntPtr]::Zero
    do {
        $hwnd = [GameMateInstallVerify.Win32]::FindWindowExW([IntPtr]::Zero, $hwnd, 'XinGameMate.MainWindow', [IntPtr]::Zero)
        if ($hwnd -ne [IntPtr]::Zero) {
            [uint32]$winPid = 0
            [void][GameMateInstallVerify.Win32]::GetWindowThreadProcessId($hwnd, [ref]$winPid)
            if ($winPid -eq [uint32]$TargetPid) {
                return [GameMateInstallVerify.Win32]::PostMessageW($hwnd, $msg, [IntPtr]::Zero, [IntPtr]::Zero)
            }
        }
    } while ($hwnd -ne [IntPtr]::Zero)
    return $false
}

function Wait-HostReady([int]$Port) {
    $deadline = [DateTime]::UtcNow.AddSeconds(25)
    while ([DateTime]::UtcNow -lt $deadline) {
        try {
            $pages = Invoke-RestMethod -Uri "http://127.0.0.1:$Port/json/list" -TimeoutSec 2
            if ($pages | Where-Object { $_.url -eq 'https://app.xin-gamemate.invalid/index.html' }) { return $true }
        } catch {}
        Start-Sleep -Milliseconds 200
    }
    return $false
}

# 1. Verify SHA256SUMS.txt matches both deliverables
$sumLines = Get-Content -LiteralPath $sumsFile | Where-Object { $_.Trim() -ne '' }
Assert-Check 'SHA256SUMS.txt lists both installer and portable ZIP' ($sumLines.Count -eq 2)
foreach ($line in $sumLines) {
    if ($line -notmatch '^([0-9a-f]{64}) \*(.+)$') { throw "Invalid SHA256SUMS line: $line" }
    $expected = $Matches[1]; $fname = $Matches[2]
    $actual = (Get-FileHash -LiteralPath (Join-Path $pkgRoot $fname) -Algorithm SHA256).Hash.ToLowerInvariant()
    Assert-Check "SHA-256 matches for $fname" ($actual -eq $expected)
}

# 2. Verify Portable ZIP extraction, version metadata, real launch & XinGameMate.GracefulQuit shutdown
# Stage temporary extract/install targets in %TEMP% (outside the workspace) to mirror real %LOCALAPPDATA% installs
# and avoid workspace file-watcher/indexer locks on newly dropped DLLs; report JSON stays under out/verification/.
$scratchRoot = Join-Path $env:TEMP ('XinGameMate-InstallVerify-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Path $scratchRoot -Force | Out-Null
try {
$portableDir = Join-Path $scratchRoot 'portable-app'
$portableData = Join-Path $scratchRoot 'portable-data'
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory($portableZip, $portableDir)
$portableExe = Join-Path $portableDir 'XinGameMate.exe'
Assert-Check 'Portable ZIP extracts complete runtime and licenses' (
    (Test-Path -LiteralPath $portableExe) -and
    (Test-Path -LiteralPath (Join-Path $portableDir 'XinGameMate.Overlay.dll')) -and
    (Test-Path -LiteralPath (Join-Path $portableDir 'XinGameMate.Overlay.x86.dll')) -and
    (Test-Path -LiteralPath (Join-Path $portableDir 'XinGameMate.OverlayHelper.x86.exe')) -and
    (Test-Path -LiteralPath (Join-Path $portableDir 'XinGameMate.Vulkan.json')) -and
    (Test-Path -LiteralPath (Join-Path $portableDir 'licenses/Vulkan-Headers.txt')) -and
    (Test-Path -LiteralPath (Join-Path $portableDir 'licenses/Chromium-CREDITS.html'))
)
$pVer = (Get-Item -LiteralPath $portableExe).VersionInfo
Assert-Check "Portable XinGameMate.exe carries Xin GameMate $version version metadata" (
    $pVer.ProductName -eq 'Xin GameMate' -and $pVer.ProductVersion -eq $version -and $pVer.CompanyName -eq 'Xinlindeyu'
)
$pHost = Start-Process -FilePath $portableExe -ArgumentList @('--gamemate-test', ('--gamemate-data-dir="' + $portableData + '"'), '--gamemate-debug-port=19371') -WindowStyle Hidden -PassThru
try {
    Assert-Check 'Portable ZIP launches real CEF host cleanly' (Wait-HostReady 19371)
    Start-Sleep -Milliseconds 800
    $sent = Send-GracefulQuitToPid $pHost.Id
    Assert-Check 'XinGameMate.GracefulQuit message delivered to portable main window' $sent
    Assert-Check 'Portable host exits cleanly on GracefulQuit' ($pHost.WaitForExit(20000) -and $pHost.ExitCode -eq 0)
    $pLog = Get-Content -LiteralPath (Join-Path $portableData 'logs/host.log') -Raw
    Assert-Check 'Portable host logs graceful_quit_received and app.shutdown_complete' ($pLog -match 'window\.graceful_quit_received' -and $pLog -match 'app\.shutdown_complete')
    $rem = @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($pHost.Id)")
    Assert-Check 'Portable host leaves zero child processes' ($rem.Count -eq 0)
} finally {
    $pHost.Refresh()
    if (-not $pHost.HasExited) { Stop-Process -Id $pHost.Id -Force -ErrorAction SilentlyContinue }
    $pHost.Dispose()
}

# 3. Verify Inno Setup silent install to isolated /DIR (zero touch to real AppData or real HKCU Vulkan)
$isoInstall = Join-Path $scratchRoot 'installed-app'
$isoData = Join-Path $scratchRoot 'installed-data'
$installProc = Start-Process -FilePath $setupExe -ArgumentList @(
    '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
    "/DIR=`"$isoInstall`"", '/TASKS=""',
    "/DATADIR=`"$isoData`"", '/NOREGISTRY'
) -Wait -PassThru
Assert-Check 'Inno Setup silent install succeeds with exit code 0' ($installProc.ExitCode -eq 0)
$installedExe = Join-Path $isoInstall 'XinGameMate.exe'
$uninstaller = Join-Path $isoInstall 'unins000.exe'
Assert-Check 'Installed directory contains app, x64/x86 overlay, helper, Vulkan manifest, licenses, and uninstaller' (
    (Test-Path -LiteralPath $installedExe) -and
    (Test-Path -LiteralPath $uninstaller) -and
    (Test-Path -LiteralPath (Join-Path $isoInstall 'XinGameMate.Overlay.dll')) -and
    (Test-Path -LiteralPath (Join-Path $isoInstall 'XinGameMate.Overlay.x86.dll')) -and
    (Test-Path -LiteralPath (Join-Path $isoInstall 'XinGameMate.OverlayHelper.x86.exe')) -and
    (Test-Path -LiteralPath (Join-Path $isoInstall 'XinGameMate.Vulkan.json')) -and
    (Test-Path -LiteralPath (Join-Path $isoInstall 'licenses/Vulkan-Headers.txt'))
)

# 4. Seed isolated user data + launch installed host -> test in-place upgrade gracefully closing host & preserving data!
New-Item -ItemType Directory -Path (Join-Path $isoData 'ai-attachments/game-1') -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $isoData 'cef/web') -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $isoData 'vulkan') -Force | Out-Null
Set-Content -LiteralPath (Join-Path $isoData 'ai-attachments/game-1/keep.jpg') -Value 'jpeg-sentinel' -NoNewline
Set-Content -LiteralPath (Join-Path $isoData 'cef/web/session-sentinel.txt') -Value 'shared-cookie-sentinel' -NoNewline
Set-Content -LiteralPath (Join-Path $isoData 'vulkan/programs.json') -Value '{"game-1":["C:\\Games\\BG3\\bg3.exe"]}' -NoNewline
Set-Content -LiteralPath (Join-Path $isoData 'vulkan/vk_loader_settings.json') -Value '{"file_format_version":"1.0.0","settings_array":[{"app_keys":["C:\\Games\\BG3\\bg3.exe"],"xin_gamemate_owned":true,"layers":[{"name":"VK_LAYER_XinGameMate_overlay","control":"on"}]},{"app_keys":["C:\\Games\\Other\\other.exe"],"layers":[{"name":"VK_LAYER_third_party","control":"on"}]}]}' -NoNewline

$iHost = Start-Process -FilePath $installedExe -ArgumentList @('--gamemate-test', ('--gamemate-data-dir="' + $isoData + '"'), '--gamemate-debug-port=19372') -WindowStyle Hidden -PassThru
try {
    Assert-Check 'Installed XinGameMate.exe starts cleanly' (Wait-HostReady 19372)
    Start-Sleep -Milliseconds 800
    # Run in-place overwrite upgrade while installed host is actively running!
    $upgradeProc = Start-Process -FilePath $setupExe -ArgumentList @(
        '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
        "/DIR=`"$isoInstall`"", '/TASKS=""',
        "/DATADIR=`"$isoData`"", '/NOREGISTRY'
    ) -Wait -PassThru
    Assert-Check 'In-place overwrite upgrade succeeds while host was running' ($upgradeProc.ExitCode -eq 0)
    $iHost.Refresh()
    Assert-Check 'Installer gracefully stopped running host during upgrade' $iHost.HasExited
    $iLog = Get-Content -LiteralPath (Join-Path $isoData 'logs/host.log') -Raw
    Assert-Check 'Upgrade triggered clean GracefulQuit + app.shutdown_complete (not force kill)' ($iLog -match 'window\.graceful_quit_received' -and $iLog -match 'app\.shutdown_complete')
    Assert-Check 'In-place upgrade preserved SQLite, AI attachments, shared web session, and Vulkan programs' (
        (Test-Path -LiteralPath (Join-Path $isoData 'library.sqlite3')) -and
        (Get-Content -LiteralPath (Join-Path $isoData 'ai-attachments/game-1/keep.jpg') -Raw) -eq 'jpeg-sentinel' -and
        (Get-Content -LiteralPath (Join-Path $isoData 'cef/web/session-sentinel.txt') -Raw) -eq 'shared-cookie-sentinel' -and
        (Test-Path -LiteralPath (Join-Path $isoData 'vulkan/programs.json'))
    )
} finally {
    $iHost.Refresh()
    if (-not $iHost.HasExited) { Stop-Process -Id $iHost.Id -Force -ErrorAction SilentlyContinue }
    $iHost.Dispose()
}

# 4a. Same-dir same-major overwrite proof (host stopped so VulkanIntegration does not rewrite sentinel):
# unins000.exe MUST NOT run, so xin_gamemate_owned stays untouched.
$vkSentinelJson = '{"file_format_version":"1.0.0","settings_array":[{"app_keys":["C:\\Games\\BG3\\bg3.exe"],"xin_gamemate_owned":true,"layers":[{"name":"VK_LAYER_XinGameMate_overlay","control":"on"}]},{"app_keys":["C:\\Games\\Other\\other.exe"],"layers":[{"name":"VK_LAYER_third_party","control":"on"}]}]}'
Set-Content -LiteralPath (Join-Path $isoData 'vulkan/vk_loader_settings.json') -Value $vkSentinelJson -NoNewline
$overwriteCheckProc = Start-Process -FilePath $setupExe -ArgumentList @(
    '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
    "/DIR=`"$isoInstall`"", '/TASKS=""',
    "/DATADIR=`"$isoData`"", '/NOREGISTRY',
    "/OLDDIR=`"$isoInstall`"", "/OLDVERSION=`"$version`""
) -Wait -PassThru
Assert-Check 'Same-dir same-major overwrite install succeeds with exit code 0' ($overwriteCheckProc.ExitCode -eq 0)
$vkAfterOverwrite = Get-Content -LiteralPath (Join-Path $isoData 'vulkan/vk_loader_settings.json') -Raw
Assert-Check 'Same-dir same-major upgrade performed direct overwrite without invoking old uninstaller' ($vkAfterOverwrite -match 'xin_gamemate_owned')

# 4b. Necessary clean-uninstall-then-install when switching install directory (preserves user data, cleanly uninstalls old dir)
$isoInstallRelocated = Join-Path $scratchRoot 'installed-app-relocated'
$relocateProc = Start-Process -FilePath $setupExe -ArgumentList @(
    '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
    "/DIR=`"$isoInstallRelocated`"", '/TASKS=""',
    "/DATADIR=`"$isoData`"", '/NOREGISTRY',
    "/OLDDIR=`"$isoInstall`"", "/OLDVERSION=`"$version`""
) -Wait -PassThru
Assert-Check 'Relocated directory upgrade triggers clean uninstall-then-install and succeeds' ($relocateProc.ExitCode -eq 0)
Start-Sleep -Milliseconds 800
Assert-Check 'Relocated upgrade uninstalled old directory binaries and installed into new directory' (
    (-not (Test-Path -LiteralPath $installedExe)) -and
    (Test-Path -LiteralPath (Join-Path $isoInstallRelocated 'XinGameMate.exe')) -and
    (Test-Path -LiteralPath (Join-Path $isoInstallRelocated 'unins000.exe'))
)
$vkAfterRelocate = Get-Content -LiteralPath (Join-Path $isoData 'vulkan/vk_loader_settings.json') -Raw
Assert-Check 'Relocated clean-uninstall executed old uninstaller Vulkan cleanup while preserving third-party layer and user data' (
    ($vkAfterRelocate -notmatch 'xin_gamemate_owned') -and
    ($vkAfterRelocate -match 'VK_LAYER_third_party') -and
    (Test-Path -LiteralPath (Join-Path $isoData 'library.sqlite3')) -and
    ((Get-Content -LiteralPath (Join-Path $isoData 'ai-attachments/game-1/keep.jpg') -Raw) -eq 'jpeg-sentinel') -and
    ((Get-Content -LiteralPath (Join-Path $isoData 'cef/web/session-sentinel.txt') -Raw) -eq 'shared-cookie-sentinel')
)

# 4c. Necessary clean-uninstall-then-install for SAME directory when upgrading across major version (0.9.0 -> current)
Set-Content -LiteralPath (Join-Path $isoData 'vulkan/vk_loader_settings.json') -Value $vkSentinelJson -NoNewline
$crossMajorProc = Start-Process -FilePath $setupExe -ArgumentList @(
    '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
    "/DIR=`"$isoInstallRelocated`"", '/TASKS=""',
    "/DATADIR=`"$isoData`"", '/NOREGISTRY',
    "/OLDDIR=`"$isoInstallRelocated`"", '/OLDVERSION="0.9.0"'
) -Wait -PassThru
Assert-Check "Same-dir cross-major upgrade (0.9.0 -> $version) triggers clean uninstall-then-install and succeeds" ($crossMajorProc.ExitCode -eq 0)
Start-Sleep -Milliseconds 800
$vkAfterMajor = Get-Content -LiteralPath (Join-Path $isoData 'vulkan/vk_loader_settings.json') -Raw
Assert-Check 'Same-dir cross-major clean-uninstall ran old uninstaller, reinstalled cleanly, and preserved all user data' (
    (Test-Path -LiteralPath (Join-Path $isoInstallRelocated 'XinGameMate.exe')) -and
    ($vkAfterMajor -notmatch 'xin_gamemate_owned') -and
    ($vkAfterMajor -match 'VK_LAYER_third_party') -and
    (Test-Path -LiteralPath (Join-Path $isoData 'library.sqlite3')) -and
    ((Get-Content -LiteralPath (Join-Path $isoData 'ai-attachments/game-1/keep.jpg') -Raw) -eq 'jpeg-sentinel')
)
# Switch active test install variables to $isoInstallRelocated for downstream locked-DLL & uninstall verification
$isoInstall = $isoInstallRelocated
$installedExe = Join-Path $isoInstall 'XinGameMate.exe'
$uninstaller = Join-Path $isoInstall 'unins000.exe'
Set-Content -LiteralPath (Join-Path $isoData 'vulkan/vk_loader_settings.json') -Value $vkSentinelJson -NoNewline

# 5. Locked XinGameMate.Overlay.dll & XinGameMate.Overlay.x86.dll checks (simulating running x64/x86 game locking overlay DLL)
foreach ($overlayName in @('XinGameMate.Overlay.dll', 'XinGameMate.Overlay.x86.dll')) {
    $lockStream = [IO.File]::Open((Join-Path $isoInstall $overlayName), [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    try {
        $lockedProc = Start-Process -FilePath $setupExe -ArgumentList @(
            '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
            "/DIR=`"$isoInstall`"", '/TASKS=""',
            "/DATADIR=`"$isoData`"", '/NOREGISTRY'
        ) -Wait -PassThru
        Assert-Check "Silent upgrade aborts cleanly when $overlayName is locked by a game" ($lockedProc.ExitCode -ne 0)
    } finally {
        $lockStream.Close()
        $lockStream.Dispose()
    }
}

# 6. Uninstall — Default Preserve Data Mode (no /PURGEDATA)
$uninstKeep = Start-Process -FilePath $uninstaller -ArgumentList @(
    '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
    "/DATADIR=`"$isoData`"", '/NOREGISTRY'
) -Wait -PassThru
Assert-Check 'Silent uninstall (preserve-data default) succeeds' ($uninstKeep.ExitCode -eq 0)
Start-Sleep -Milliseconds 1200
Assert-Check 'Uninstall removed installed XinGameMate.exe, x64/x86 overlay DLLs, and x86 helper' (
    -not (Test-Path -LiteralPath $installedExe) -and
    -not (Test-Path -LiteralPath (Join-Path $isoInstall 'XinGameMate.Overlay.dll')) -and
    -not (Test-Path -LiteralPath (Join-Path $isoInstall 'XinGameMate.Overlay.x86.dll')) -and
    -not (Test-Path -LiteralPath (Join-Path $isoInstall 'XinGameMate.OverlayHelper.x86.exe'))
)
Assert-Check 'Default uninstall preserved user SQLite, AI attachments, web session, and vulkan/programs.json' (
    (Test-Path -LiteralPath (Join-Path $isoData 'library.sqlite3')) -and
    (Test-Path -LiteralPath (Join-Path $isoData 'ai-attachments/game-1/keep.jpg')) -and
    (Test-Path -LiteralPath (Join-Path $isoData 'cef/web/session-sentinel.txt')) -and
    (Test-Path -LiteralPath (Join-Path $isoData 'vulkan/programs.json'))
)
$vkAfterKeep = Get-Content -LiteralPath (Join-Path $isoData 'vulkan/vk_loader_settings.json') -Raw
Assert-Check 'Uninstall surgically stripped xin_gamemate_owned while keeping third-party Vulkan layer intact' (
    ($vkAfterKeep -notmatch 'VK_LAYER_XinGameMate_overlay') -and
    ($vkAfterKeep -notmatch 'xin_gamemate_owned') -and
    ($vkAfterKeep -match 'VK_LAYER_third_party')
)

# 7. Reinstall + Uninstall with explicit /PURGEDATA
$reinstall = Start-Process -FilePath $setupExe -ArgumentList @(
    '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
    "/DIR=`"$isoInstall`"", '/TASKS=""',
    "/DATADIR=`"$isoData`"", '/NOREGISTRY'
) -Wait -PassThru
Assert-Check 'Reinstall after preserve-data uninstall succeeds' ($reinstall.ExitCode -eq 0 -and (Test-Path -LiteralPath $installedExe))
$uninstPurge = Start-Process -FilePath (Join-Path $isoInstall 'unins000.exe') -ArgumentList @(
    '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
    '/PURGEDATA', "/DATADIR=`"$isoData`"", '/NOREGISTRY'
) -Wait -PassThru
Assert-Check 'Silent uninstall with /PURGEDATA succeeds' ($uninstPurge.ExitCode -eq 0)
Start-Sleep -Milliseconds 1200
Assert-Check '/PURGEDATA uninstall completely removed isolated app directory and isolated user data directory' (
    -not (Test-Path -LiteralPath $installedExe) -and -not (Test-Path -LiteralPath $isoData)
)

# 8. Zero-contamination guard on real user data, Vulkan registry, Uninstall key & Start Menu
$realDbMetaAfter = if (Test-Path -LiteralPath (Join-Path $realDataDir 'library.sqlite3')) {
    $item = Get-Item -LiteralPath (Join-Path $realDataDir 'library.sqlite3')
    "$($item.Length)|$($item.LastWriteTimeUtc.Ticks)"
} else { 'ABSENT' }
$realVkRegAfter = @(Get-ItemProperty -Path 'HKCU:\SOFTWARE\Khronos\Vulkan\LoaderSettings' -ErrorAction SilentlyContinue |
    ForEach-Object { $_.PSObject.Properties | Where-Object { $_.Name -notlike 'PS*' } | ForEach-Object { "$($_.Name)=$($_.Value)" } }) -join ';'
$realUninstRegAfter = if (Test-Path -LiteralPath $uninstKey) {
    @(Get-ItemProperty -LiteralPath $uninstKey |
        ForEach-Object { $_.PSObject.Properties | Where-Object { $_.Name -notlike 'PS*' } | Sort-Object Name | ForEach-Object { "$($_.Name)=$($_.Value)" } }) -join ';'
} else { 'ABSENT' }
$realStartMenuAfter = if (Test-Path -LiteralPath $startMenuPath) {
    $smItem = Get-Item -LiteralPath $startMenuPath
    "$($smItem.Length)|$($smItem.LastWriteTimeUtc.Ticks)"
} else { 'ABSENT' }
Assert-Check 'Real %LOCALAPPDATA%\XinGameMate\library.sqlite3 completely untouched' ($realDbMeta -eq $realDbMetaAfter)
Assert-Check 'Real HKCU\SOFTWARE\Khronos\Vulkan\LoaderSettings completely untouched' ($realVkReg -eq $realVkRegAfter)
Assert-Check 'Real HKCU Uninstall registry entry completely untouched' ($realUninstReg -eq $realUninstRegAfter)
Assert-Check 'Real Start Menu shortcut completely untouched' ($realStartMenu -eq $realStartMenuAfter)

$reportPath = Join-Path $outputRoot 'installer-verification.json'
[ordered]@{
    verifiedAtUtc = [DateTime]::UtcNow.ToString('o')
    version       = $version
    checksPassed  = $checks.Count
    checks        = $checks
} | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $reportPath -Encoding UTF8
Write-Output "Installer & Portable ZIP verification PASSED ($($checks.Count) checks): $reportPath"
} finally {
    if (Test-Path -LiteralPath $scratchRoot) {
        Remove-Item -LiteralPath $scratchRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}
