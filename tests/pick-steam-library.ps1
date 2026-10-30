#Requires -Version 7.0
param([int]$HostProcessId, [string]$Directory, [string]$Screenshot, [switch]$Cancel)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
$automation = [System.Windows.Automation.AutomationElement]
$condition = [System.Windows.Automation.PropertyCondition]::new($automation::ProcessIdProperty, $HostProcessId)
$dialog = $null
$observed = @()
for ($attempt = 0; $attempt -lt 80 -and -not $dialog; $attempt++) {
    foreach ($window in $automation::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children, $condition)) {
        $observed += $window.Current.ClassName + ': ' + $window.Current.Name
        if ($window.Current.ClassName -eq '#32770' -and $window.Current.Name -eq '选择 Steam 或安装库目录') { $dialog = $window; break }
        $dialogCondition = [System.Windows.Automation.AndCondition]::new($condition, [System.Windows.Automation.PropertyCondition]::new($automation::ClassNameProperty, '#32770'))
        foreach ($child in $window.FindAll([System.Windows.Automation.TreeScope]::Descendants, $dialogCondition)) {
            $observed += $child.Current.ClassName + ': ' + $child.Current.Name
            if ($child.Current.Name -eq '选择 Steam 或安装库目录') { $dialog = $child; break }
        }
    }
    if (-not $dialog) { Start-Sleep -Milliseconds 100 }
}
if (-not $dialog) { throw ('The test host did not expose its Steam directory picker: ' + (($observed | Select-Object -Unique) -join '; ')) }
Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class PickerCapture {
  [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left, Top, Right, Bottom; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect rect);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr window, StringBuilder name, int length);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wparam, string text);
  [DllImport("user32.dll", SetLastError=true)] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wparam, IntPtr lparam);
  public delegate bool Child(IntPtr window, IntPtr data);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr window, Child callback, IntPtr data);
  public static IntPtr FolderField(IntPtr window) {
    IntPtr found=IntPtr.Zero; int bottom=int.MinValue;
    EnumChildWindows(window,(child,data)=>{
      var name=new StringBuilder(64); GetClassName(child,name,64); Rect rect;
      if(name.ToString()=="Edit" && IsWindowVisible(child) && GetWindowRect(child,out rect) && rect.Top>bottom) { found=child; bottom=rect.Top; }
      return true;
    },IntPtr.Zero);
    return found;
  }
}
'@
$handle = [IntPtr]$dialog.Current.NativeWindowHandle
if ($Screenshot) {
    Add-Type -AssemblyName System.Drawing
    $rect = [PickerCapture+Rect]::new()
    if ([PickerCapture]::GetWindowRect($handle, [ref]$rect)) {
        $bitmap = [Drawing.Bitmap]::new($rect.Right - $rect.Left, $rect.Bottom - $rect.Top)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        $dc = $graphics.GetHdc()
        try { if ([PickerCapture]::PrintWindow($handle, $dc, 2)) { $graphics.ReleaseHdc($dc); $dc = [IntPtr]::Zero; $bitmap.Save([IO.Path]::GetFullPath($Screenshot)) } }
        finally { if ($dc -ne [IntPtr]::Zero) { $graphics.ReleaseHdc($dc) }; $graphics.Dispose(); $bitmap.Dispose() }
    }
}
$button = [PickerCapture]::GetDlgItem($handle, $(if ($Cancel) { 2 } else { 1 }))
if ($button -eq [IntPtr]::Zero -or -not [PickerCapture]::IsWindowVisible($button)) { throw 'The native folder action is not visible.' }
if (-not $Cancel) {
    if (-not (Test-Path -LiteralPath $Directory -PathType Container)) { throw 'Fixture directory does not exist.' }
    $edit = [PickerCapture]::FolderField($handle)
    if ($edit -eq [IntPtr]::Zero) { throw 'The observed native folder field is missing.' }
    [void][PickerCapture]::SendMessage($edit, 0x000C, [IntPtr]::Zero, [IO.Path]::GetFullPath($Directory))
}
if (-not [PickerCapture]::PostMessage($button, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)) { throw 'The native folder action could not be sent.' }
Write-Output $(if ($Cancel) { 'Cancelled the test Steam picker.' } else { 'Selected the fixture Steam library.' })
