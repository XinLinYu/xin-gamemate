#Requires -Version 7.0
param(
    [Parameter(Mandatory)][string]$ExecutablePath,
    [Parameter(Mandatory)][string]$IconPath
)
$ErrorActionPreference = 'Stop'
$executable = (Resolve-Path -LiteralPath $ExecutablePath).Path
$icon = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $IconPath).Path)
if ($icon.Length -lt 6 -or [BitConverter]::ToUInt16($icon, 0) -ne 0 -or [BitConverter]::ToUInt16($icon, 2) -ne 1) {
    throw 'Expected a Windows ICO file.'
}
$count = [BitConverter]::ToUInt16($icon, 4)
if ($count -eq 0 -or $icon.Length -lt 6 + 16 * $count) { throw 'ICO directory is incomplete.' }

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
    $committed = [GameMateBuild.IconResources]::EndUpdateResourceW($update, $false)
    $commitError = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
    $update = [IntPtr]::Zero
    if (-not $committed) { throw [ComponentModel.Win32Exception]::new($commitError, 'Cannot save application icon resources.') }
} finally {
    $writer.Dispose()
    $groupStream.Dispose()
    if ($update -ne [IntPtr]::Zero) { [void][GameMateBuild.IconResources]::EndUpdateResourceW($update, $true) }
}
