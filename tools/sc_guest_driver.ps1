param(
    [string]$Script = 'C:\sd\sc_driver.cmd',
    [string]$Out = 'C:\sd\sc_win.txt'
)
# SC 的客户区是 800x540、无边框；这里按 DFM 坐标点它的自绘控件。
# 为什么必须在 guest 里点：SC 的页签是自绘按钮（TMlSkinButton），键盘根本摸不到，
# 而「开始封装」在第五个页签上 —— 不切页签，Alt+R 只会撞到「一键修复」。
$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName System.Windows.Forms
Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class SC {
    public delegate bool EnumProc(IntPtr h, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    public static IntPtr Find(string cls) {
        IntPtr found = IntPtr.Zero;
        EnumWindows(delegate(IntPtr h, IntPtr lp) {
            if (!IsWindowVisible(h)) return true;
            StringBuilder c = new StringBuilder(512); GetClassName(h, c, 512);
            if (c.ToString() == cls) { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found;
    }
    public static void Click(int x, int y) {
        SetCursorPos(x, y);
        System.Threading.Thread.Sleep(120);
        mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
        mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
    }
}
'@

$log = New-Object System.Collections.Generic.List[string]
$h = [SC]::Find('TScmf')
if ($h -eq [IntPtr]::Zero) { 'NO_SC_WINDOW' | Out-File -Encoding utf8 $Out; exit 2 }
[SC]::BringWindowToTop($h) | Out-Null
[SC]::SetForegroundWindow($h) | Out-Null
Start-Sleep -Milliseconds 500

$wr = New-Object SC+RECT
$cr = New-Object SC+RECT
[SC]::GetWindowRect($h, [ref]$wr) | Out-Null
[SC]::GetClientRect($h, [ref]$cr) | Out-Null
# 无边框窗口：客户区原点 = 窗口左上角
$ox = $wr.Left
$oy = $wr.Top
$log.Add("WINDOW $($wr.Left),$($wr.Top) $($wr.Right - $wr.Left)x$($wr.Bottom - $wr.Top) CLIENT $($cr.Right)x$($cr.Bottom)")

# DFM 里五个页签按钮的中心（客户区坐标）
$tabs = @( @(66, 62), @(172, 62), @(278, 62), @(384, 62), @(490, 62) )

foreach ($line in (Get-Content $Script)) {
    $s = $line.Trim()
    if ($s -eq '' -or $s.StartsWith('#')) { continue }
    $p = $s.Split(' ')
    switch ($p[0].ToUpper()) {
        'TAB' {
            $i = [int]$p[1]
            $x = $ox + $tabs[$i][0]
            $y = $oy + $tabs[$i][1]
            [SC]::Click($x, $y)
            $log.Add("TAB $i -> $x,$y")
            Start-Sleep -Milliseconds 900
        }
        'CLICK' {
            $x = $ox + [int]$p[1]
            $y = $oy + [int]$p[2]
            [SC]::Click($x, $y)
            $log.Add("CLICK $($p[1]),$($p[2]) -> $x,$y")
            Start-Sleep -Milliseconds 700
        }
        'KEY' {
            $keys = $p[1..($p.Length - 1)] -join ' '
            [System.Windows.Forms.SendKeys]::SendWait($keys)
            $log.Add("KEY $keys")
            Start-Sleep -Milliseconds 500
        }
        'FOCUS' {
            [SC]::BringWindowToTop($h) | Out-Null
            [SC]::SetForegroundWindow($h) | Out-Null
            $log.Add("FOCUS")
            Start-Sleep -Milliseconds 500
        }
        'SLEEP' { Start-Sleep -Milliseconds ([int]$p[1]); $log.Add("SLEEP $($p[1])") }
        default { $log.Add("SKIP $s") }
    }
}
$log.Add("FINAL_FOREGROUND " + [SC]::GetForegroundWindow())
$log | Out-File -Encoding utf8 $Out
