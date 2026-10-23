param([Parameter(Mandatory)][ValidateSet('Guide', 'Login', 'Play', 'Account', 'Close')][string]$Action)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = New-Object System.Text.UTF8Encoding
$expectedHost = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\build\preview.exe'))
$candidates = @(Get-Process -Name preview -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $expectedHost -and $_.MainWindowHandle -ne 0 })
if ($candidates.Count -ne 1) { throw 'Expected exactly one isolated DLL acceptance host window' }
$target = $candidates[0]
if ($Action -eq 'Close') {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    if (-not $target.CloseMainWindow() -or -not $target.WaitForExit(20000)) { throw 'DLL acceptance host did not close cleanly' }
    [pscustomobject]@{closed=$true;elapsedMs=$timer.ElapsedMilliseconds} | ConvertTo-Json -Compress
    exit 0
}
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class YaoZhuAcceptanceWindow {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessageW(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")]
    public static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowTextW(IntPtr window, StringBuilder text, int length);
}
'@
if ($Action -eq 'Account') {
    $loginButton = [YaoZhuAcceptanceWindow]::GetDlgItem($target.MainWindowHandle, 1011)
    $accountLabel = [YaoZhuAcceptanceWindow]::GetDlgItem($target.MainWindowHandle, 1013)
    $name = New-Object System.Text.StringBuilder 256
    [YaoZhuAcceptanceWindow]::GetWindowTextW($accountLabel, $name, $name.Capacity) | Out-Null
    [pscustomobject]@{loginVisible=[YaoZhuAcceptanceWindow]::IsWindowVisible($loginButton);nicknameVisible=[YaoZhuAcceptanceWindow]::IsWindowVisible($accountLabel);nickname=$name.ToString()} | ConvertTo-Json -Compress
    exit 0
}
$commands = @{Guide=1010;Login=1011;Play=1012}
[YaoZhuAcceptanceWindow]::SendMessageW($target.MainWindowHandle, 0x0111, [IntPtr]$commands[$Action], [IntPtr]::Zero) | Out-Null
Write-Output $Action
