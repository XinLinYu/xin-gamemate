#Requires -Version 7.0
param(
    [Parameter(Mandatory)][string]$ExecutablePath,
    [Parameter(Mandatory)][string]$IconPath,
    [string]$ProductName,
    [string]$CompanyName,
    [string]$FileDescription,
    [string]$FileVersion,
    [string]$ProductVersion,
    [string]$OriginalFilename
)
$ErrorActionPreference = 'Stop'
$executable = (Resolve-Path -LiteralPath $ExecutablePath).Path
$icon = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $IconPath).Path)
if ($icon.Length -lt 6 -or [BitConverter]::ToUInt16($icon, 0) -ne 0 -or [BitConverter]::ToUInt16($icon, 2) -ne 1) {
    throw 'Expected a Windows ICO file.'
}
$count = [BitConverter]::ToUInt16($icon, 4)
if ($count -eq 0 -or $icon.Length -lt 6 + 16 * $count) { throw 'ICO directory is incomplete.' }

function Write-AlignedZero([IO.BinaryWriter]$Writer) {
    $rem = [int]($Writer.BaseStream.Position % 4)
    if ($rem -ne 0) {
        for ($i = 0; $i -lt (4 - $rem); $i++) { $Writer.Write([byte]0) }
    }
}

function Build-VersionNode([string]$Key, [uint16]$Type, [byte[]]$ValueBytes, [uint16]$ValueLength, [byte[][]]$Children) {
    $ms = [IO.MemoryStream]::new()
    $w = [IO.BinaryWriter]::new($ms)
    try {
        $w.Write([uint16]0) # placeholder for wLength
        $w.Write([uint16]$ValueLength)
        $w.Write([uint16]$Type)
        $keyBytes = [Text.Encoding]::Unicode.GetBytes($Key + "`0")
        $w.Write($keyBytes)
        Write-AlignedZero $w
        if ($ValueBytes -and $ValueBytes.Length -gt 0) {
            $w.Write($ValueBytes)
        }
        if ($Children -and $Children.Length -gt 0) {
            foreach ($child in $Children) {
                Write-AlignedZero $w
                $w.Write($child)
            }
        }
        $w.Flush()
        $bytes = $ms.ToArray()
        [Array]::Copy([BitConverter]::GetBytes([uint16]$bytes.Length), 0, $bytes, 0, 2)
        return $bytes
    } finally {
        $w.Dispose()
        $ms.Dispose()
    }
}

function Build-VersionInfoBlob([string]$ProdName, [string]$Company, [string]$Desc, [string]$FileVer, [string]$ProdVer, [string]$OrigName) {
    $parts = @($FileVer -split '\.' | ForEach-Object { [uint16]([int]$_) })
    while ($parts.Count -lt 4) { $parts += [uint16]0 }
    $verMS = ([uint32]$parts[0] -shl 16) -bor [uint32]$parts[1]
    $verLS = ([uint32]$parts[2] -shl 16) -bor [uint32]$parts[3]
    $flags = if ($ProdVer -match '-') { [uint32]0x00000002 } else { [uint32]0 }

    $fixedStream = [IO.MemoryStream]::new()
    $fw = [IO.BinaryWriter]::new($fixedStream)
    try {
        $fw.Write([Convert]::ToUInt32('FEEF04BD', 16)) # dwSignature
        $fw.Write([uint32]0x00010000) # dwStrucVersion
        $fw.Write([uint32]$verMS)     # dwFileVersionMS
        $fw.Write([uint32]$verLS)     # dwFileVersionLS
        $fw.Write([uint32]$verMS)     # dwProductVersionMS
        $fw.Write([uint32]$verLS)     # dwProductVersionLS
        $fw.Write([uint32]0x0000003F) # dwFileFlagsMask
        $fw.Write([uint32]$flags)     # dwFileFlags
        $fw.Write([uint32]0x00040004) # VOS_NT_WINDOWS32
        $fw.Write([uint32]0x00000001) # VFT_APP
        $fw.Write([uint32]0)          # dwFileSubtype
        $fw.Write([uint32]0)          # dwFileDateMS
        $fw.Write([uint32]0)          # dwFileDateLS
        $fw.Flush()
        $fixedBytes = $fixedStream.ToArray()
    } finally {
        $fw.Dispose()
        $fixedStream.Dispose()
    }

    $strings = [ordered]@{
        CompanyName      = $Company
        FileDescription  = $Desc
        FileVersion      = $ProdVer
        InternalName     = [IO.Path]::GetFileNameWithoutExtension($OrigName)
        LegalCopyright   = "Copyright (C) 2026 $Company"
        OriginalFilename = $OrigName
        ProductName      = $ProdName
        ProductVersion   = $ProdVer
    }
    $stringNodes = @()
    foreach ($entry in $strings.GetEnumerator()) {
        $valStr = [string]$entry.Value + "`0"
        $valBytes = [Text.Encoding]::Unicode.GetBytes($valStr)
        $stringNodes += ,(Build-VersionNode $entry.Key 1 $valBytes ([uint16]$valStr.Length) @())
    }
    $stringTable = Build-VersionNode '040904B0' 1 $null 0 $stringNodes
    $stringFileInfo = Build-VersionNode 'StringFileInfo' 1 $null 0 @(, $stringTable)

    $transBytes = [byte[]]@(0x09, 0x04, 0xB0, 0x04) # 0x0409, 1200
    $varNode = Build-VersionNode 'Translation' 0 $transBytes ([uint16]$transBytes.Length) @()
    $varFileInfo = Build-VersionNode 'VarFileInfo' 1 $null 0 @(, $varNode)

    return Build-VersionNode 'VS_VERSION_INFO' 0 $fixedBytes ([uint16]$fixedBytes.Length) @($stringFileInfo, $varFileInfo)
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace GameMateBuild {
    public static class IconResources {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
        public static extern IntPtr BeginUpdateResourceW(string fileName, bool deleteExisting);
        [DllImport("kernel32.dll", ExactSpelling = true, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool UpdateResourceW(IntPtr handle, IntPtr type, IntPtr name, ushort language, byte[] data, uint size);
        [DllImport("kernel32.dll", ExactSpelling = true, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool EndUpdateResourceW(IntPtr handle, bool discard);
    }
}
'@

# Preserve the CEF bootstrap code, manifest and other existing resources.
$update = [GameMateBuild.IconResources]::BeginUpdateResourceW($executable, $false)
if ($update -eq [IntPtr]::Zero) { throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error(), 'Cannot open application resources.') }
$groupStream = [IO.MemoryStream]::new()
$writer = [IO.BinaryWriter]::new($groupStream)
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$count)
    for ($index = 0; $index -lt $count; $index++) {
        $entry = 6 + 16 * $index
        $length = [BitConverter]::ToUInt32($icon, $entry + 8)
        $offset = [BitConverter]::ToUInt32($icon, $entry + 12)
        if ($length -eq 0 -or [long]$offset + $length -gt $icon.Length) { throw 'ICO image data is incomplete.' }
        $image = [byte[]]::new($length)
        [Array]::Copy($icon, $offset, $image, 0, $length)
        # Keep the pinned bootstrap's existing icon image IDs 1-8 intact.
        $id = $index + 101
        if (-not [GameMateBuild.IconResources]::UpdateResourceW($update, [IntPtr]3, [IntPtr]$id, 0, $image, $length)) {
            throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error(), 'Cannot write application icon image.')
        }
        $writer.Write($icon, $entry, 12)
        $writer.Write([uint16]$id)
    }
    $writer.Flush()
    $group = $groupStream.ToArray()
    # Group 101 is loaded by HostWindow from the main executable.
    if (-not [GameMateBuild.IconResources]::UpdateResourceW($update, [IntPtr]14, [IntPtr]101, 0, $group, $group.Length)) {
        throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error(), 'Cannot write application icon group.')
    }
    if ($ProductName -and $CompanyName -and $FileVersion -and $ProductVersion) {
        $desc = if ($FileDescription) { $FileDescription } else { $ProductName }
        $orig = if ($OriginalFilename) { $OriginalFilename } else { [IO.Path]::GetFileName($executable) }
        $verBlob = Build-VersionInfoBlob $ProductName $CompanyName $desc $FileVersion $ProductVersion $orig
        # Replace bootstrap's RT_VERSION (#1, US English 0x0409) with Xin GameMate metadata.
        if (-not [GameMateBuild.IconResources]::UpdateResourceW($update, [IntPtr]16, [IntPtr]1, 0x0409, $verBlob, [uint32]$verBlob.Length)) {
            throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error(), 'Cannot write application version resource.')
        }
    }
    $committed = [GameMateBuild.IconResources]::EndUpdateResourceW($update, $false)
    $commitError = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
    $update = [IntPtr]::Zero
    if (-not $committed) { throw [ComponentModel.Win32Exception]::new($commitError, 'Cannot save application icon resources.') }
} finally {
    $writer.Dispose()
    $groupStream.Dispose()
    if ($update -ne [IntPtr]::Zero) { [void][GameMateBuild.IconResources]::EndUpdateResourceW($update, $true) }
}
