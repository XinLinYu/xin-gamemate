#Requires -Version 7.0
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$scriptPath = Join-Path $PSScriptRoot '../scripts/build-cef-media.ps1'
$tokens = $null
$parseErrors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile($scriptPath, [ref]$tokens, [ref]$parseErrors)
if ($parseErrors.Count) { throw ($parseErrors.Message -join "`n") }
# Load the real boundary checks without running Chromium or its preparation hooks.
foreach ($definition in $ast.FindAll({ param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] }, $false)) {
    . ([scriptblock]::Create($definition.Extent.Text))
}
$preparationAst = [Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot '../scripts/prepare-cef.ps1'), [ref]$tokens, [ref]$parseErrors)
if ($parseErrors.Count) { throw ($parseErrors.Message -join "`n") }
foreach ($definition in $preparationAst.FindAll({ param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] }, $false)) {
    . ([scriptblock]::Create($definition.Extent.Text))
}
$passed = 0
function Assert-Workflow([bool]$Condition, [string]$Name) {
    if (-not $Condition) { throw "FAILED: $Name" }
    $script:passed++
    Write-Output "PASS: $Name"
}
function Assert-Rejected([scriptblock]$Action, [string]$Expected, [string]$Name) {
    $message = $null
    try { & $Action } catch { $message = $_.Exception.Message }
    Assert-Workflow ($message -like "*$Expected*") $Name
}
$temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$fixture = Join-Path $temp ('gamemate-media-workflow-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixture | Out-Null
try {
    $gn = [ordered]@{ proprietary_codecs = 'true'; ffmpeg_branding = '"Chrome"'; target_cpu = '"x64"' }
    $version = '152.0.14+g8a0b5b9+chromium-152.0.7977.167'
    $mediaManifest = [PSCustomObject]@{ CefVersion = $version; GnArguments = [PSCustomObject]@{ proprietary_codecs = 'true'; ffmpeg_branding = '"Chrome"' }; PlaybackValidation = 'Pending' }
    Assert-MediaManifest $mediaManifest $version
    Assert-Workflow $true 'A newly built media SDK can be compiled before playback acceptance'
    Assert-Rejected { Assert-MediaManifest $mediaManifest 'another-version' } 'does not match' 'Media preparation rejects a different pinned version'
    $mediaManifest.GnArguments.proprietary_codecs = 'false'
    Assert-Rejected { Assert-MediaManifest $mediaManifest $version } 'does not match' 'Same-version standard codecs cannot satisfy media preparation'
    $mediaManifest.GnArguments.proprietary_codecs = 'true'; $mediaManifest.GnArguments.ffmpeg_branding = 'Chromium'
    Assert-Rejected { Assert-MediaManifest $mediaManifest $version } 'does not match' 'Standard FFmpeg branding cannot satisfy media preparation'
    $presets = Get-Content -LiteralPath (Join-Path $PSScriptRoot '../CMakePresets.json') -Raw | ConvertFrom-Json
    Assert-Workflow (($presets.configurePresets | Where-Object name -eq 'windows-x64').cacheVariables.CEF_ROOT -eq '${sourceDir}/.deps/cef-media') 'The normal IDE preset selects the media SDK'
    Assert-Workflow (-not (Test-MediaConfiguration $fixture $gn)) 'Missing configuration is not ready'
    $argsFile = Join-Path $fixture 'args.gn'
    $argsText = "proprietary_codecs = true`nffmpeg_branding = `"Chrome`"`ntarget_cpu = `"x64`"`n"
    Set-Content -LiteralPath $argsFile -Value $argsText -NoNewline
    Assert-Workflow (-not (Test-MediaConfiguration $fixture $gn)) 'args.gn alone is not a configured build'
    Set-Content -LiteralPath (Join-Path $fixture 'build.ninja') -Value '# offline fixture'
    Assert-Workflow (Test-MediaConfiguration $fixture $gn) 'Matching media arguments are accepted'
    foreach ($change in @(@('true', 'false'), @('Chrome', 'Chromium'), @('x64', 'x86'))) {
        Set-Content -LiteralPath $argsFile -Value $argsText.Replace($change[0], $change[1]) -NoNewline
        Assert-Workflow (-not (Test-MediaConfiguration $fixture $gn)) "Changed argument is rejected: $($change[0])"
    }
    Set-Content -LiteralPath $argsFile -Value $argsText.Replace("`n", "`r`n") -NoNewline
    Assert-Workflow (Test-MediaConfiguration $fixture $gn) 'CRLF configuration is accepted'

    $outputs = Get-MediaOutputs $fixture
    Assert-Workflow ($outputs.Count -eq 4 -and @($outputs.Values | Where-Object { $_ }).Count -eq 0) 'All required runtime outputs start missing'
    foreach ($name in $outputs.Keys) { [IO.File]::WriteAllBytes((Join-Path $fixture $name), [byte[]]@()) }
    Assert-Workflow (@((Get-MediaOutputs $fixture).Values | Where-Object { $_ }).Count -eq 0) 'Empty runtime files are not successful outputs'
    foreach ($name in $outputs.Keys) { Set-Content -LiteralPath (Join-Path $fixture $name) -Value 'offline fixture, never executed' }
    Assert-Workflow (@((Get-MediaOutputs $fixture).Values | Where-Object { -not $_ }).Count -eq 0) 'The four nonempty outputs include libcef.dll.lib'

    $sdk = Join-Path $fixture 'sdk'
    $pin = (Get-Content -LiteralPath (Join-Path $PSScriptRoot '../cmake/cef-version.json') -Raw | ConvertFrom-Json).version
    Assert-Rejected { Assert-MediaSdk $sdk $pin } 'Incomplete CEF SDK' 'Runtime files alone cannot become a developer SDK'
    foreach ($file in @('include/cef_version.h', 'cmake/FindCEF.cmake', 'libcef_dll/CMakeLists.txt',
        'Release/libcef.dll', 'Release/libcef.lib', 'Release/bootstrap.exe', 'Release/bootstrapc.exe',
        'Resources/resources.pak', 'Resources/icudtl.dat', 'Resources/locales/en-US.pak', 'LICENSE.txt', 'README.txt', 'CREDITS.html')) {
        $path = Join-Path $sdk $file
        New-Item -ItemType Directory -Path (Split-Path -Parent $path) -Force | Out-Null
        Set-Content -LiteralPath $path -Value 'offline fixture, never executed'
    }
    $header = Join-Path $sdk 'include/cef_version.h'
    Set-Content -LiteralPath $header -Value ('#define CEF_VERSION "' + $pin + '"')
    Assert-MediaSdk $sdk $pin
    Assert-Workflow $true 'A complete SDK with the pinned version is accepted'
    Set-Content -LiteralPath $header -Value '#define CEF_VERSION "another-version"'
    Assert-Rejected { Assert-MediaSdk $sdk $pin } 'does not match' 'A different SDK version is rejected'
    Assert-Workflow (-not (Test-Path -LiteralPath (Join-Path $sdk '.gamemate-version'))) 'Validation never marks an unverified SDK as prepared'

    Assert-Rejected { Assert-MediaBuildSucceeded $fixture } 'successful -Stage Build' 'Packaging requires a completed successful build'
    $oldReceipt = Join-Path $fixture 'media-build-1.log.ninja.json'
    Set-Content -LiteralPath $oldReceipt -Value '{"Status":"Succeeded","ExitCode":0}'
    (Get-Item -LiteralPath $oldReceipt).LastWriteTime = [datetime]'2020-01-01'
    Assert-MediaBuildSucceeded $fixture
    Assert-Workflow $true 'A successful build receipt opens the packaging gate'
    $newReceipt = Join-Path $fixture 'media-build-2.log.ninja.json'
    Set-Content -LiteralPath $newReceipt -Value '{"Status":"Failed","ExitCode":1}'
    (Get-Item -LiteralPath $newReceipt).LastWriteTime = [datetime]'2021-01-01'
    Assert-Rejected { Assert-MediaBuildSucceeded $fixture } 'latest build did not succeed' 'A new failed build cannot reuse an older success to package'
    Set-Content -LiteralPath $newReceipt -Value '{"Status":"Running","ExitCode":null}'
    Assert-Rejected { Assert-MediaBuildSucceeded $fixture } 'latest build did not succeed' 'A running keep-going build cannot be packaged early'

    $Stage = 'Build'
    $log = Join-Path $fixture 'native.log'
    $state = [ordered]@{ ExitCode = $null }
    $git = (Get-Command git.exe -ErrorAction Stop).Source
    $workingDirectory = (Get-Location).Path
    Invoke-MediaCommand $git @('--version') $fixture | Out-Null
    Assert-Workflow ($state.ExitCode -eq 0) 'Foreground native success preserves exit code zero'
    Assert-Workflow ((Get-Content -LiteralPath $log -Raw) -match 'git version') 'Foreground output is also logged'
    Assert-Rejected { Invoke-MediaCommand $git @('--invalid-gamemate-workflow-test-option') $fixture | Out-Null } 'command failed' 'Native failure is not reported as success'
    Assert-Workflow ($state.ExitCode -ne 0) 'Native failure preserves its nonzero exit code'
    Assert-Workflow ((Get-Location).Path -eq $workingDirectory) 'Native failure restores the working directory'

    # Exercise the production Build dispatch with only the native launch replaced.
    $buildDispatch = $ast.Find({ param($node)
        $node -is [Management.Automation.Language.IfStatementAst] -and
        $node.Extent.Text.StartsWith('if ($Stage -eq ''Build'')') -and
        $node.Extent.Text.Contains('Invoke-MediaCommand')
    }, $true)
    if (-not $buildDispatch) { throw 'Build dispatch was not found.' }
    foreach ($continueOnFailure in @($false, $true)) {
        $launch = & {
            function Invoke-MediaCommand([string]$Executable, [string[]]$Arguments, [string]$Directory) {
                [PSCustomObject]@{ Arguments = $Arguments }
            }
            $KeepGoing = $continueOnFailure; $Jobs = 4; $ninja = 'not-executed'; $source = $fixture
            & ([scriptblock]::Create($buildDispatch.Extent.Text))
        }
        $expected = '-C out/Release_GN_x64 -j 4 ' + $(if ($continueOnFailure) { '-k 0 ' }) + 'libcef bootstrap bootstrapc'
        Assert-Workflow (($launch.Arguments -join ' ') -eq $expected) "KeepGoing=$continueOnFailure preserves jobs and all required targets"
    }

    $prefix = 'GAMEMATE_MEDIA_TEST_' + [guid]::NewGuid().ToString('N')
    $values = [ordered]@{ ($prefix + '_ABSENT') = $null; ($prefix + '_EMPTY') = ''; ($prefix + '_VALUE') = 'original' }
    try {
        foreach ($key in $values.Keys) { Set-Item -LiteralPath "Env:$key" -Value 'configured' }
        Restore-MediaEnvironment $values
        Assert-Workflow ($null -eq [Environment]::GetEnvironmentVariable(($prefix + '_ABSENT'), 'Process')) 'Originally absent environment variables are removed, not left empty'
        Assert-Workflow ([Environment]::GetEnvironmentVariable(($prefix + '_EMPTY'), 'Process') -ceq '') 'Originally empty environment variables stay empty'
        Assert-Workflow ([Environment]::GetEnvironmentVariable(($prefix + '_VALUE'), 'Process') -ceq 'original') 'Original environment values are restored'
    } finally {
        foreach ($key in $values.Keys) { Remove-Item -LiteralPath "Env:$key" -ErrorAction SilentlyContinue }
    }
    Write-Output "$passed workflow checks passed; no Chromium compilation or downloads were run."
} finally {
    $resolved = [IO.Path]::GetFullPath($fixture)
    if (-not $resolved.StartsWith($temp + $(if ($temp.EndsWith([IO.Path]::DirectorySeparatorChar)) { '' } else { [IO.Path]::DirectorySeparatorChar }), [StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($resolved) -notlike 'gamemate-media-workflow-*') { throw 'Fixture cleanup escaped the user temp directory.' }
    if (Test-Path -LiteralPath $resolved) { Remove-Item -LiteralPath $resolved -Recurse -Force }
}
