param(
    [string]$Script = 'C:\sd\sc_driver.cmd',
    [string]$Out = 'C:\sd\sc_win.txt'
)
# SC 的客户区是 800x540、无边框；这里按 DFM 坐标点它的自绘控件。
# 为什么必须在 guest 里点：SC 的页签是自绘按钮（TMlSkinButton），键盘根本摸不到，
# 而「开始封装」在第五个页签上 —— 不切页签，Alt+R 只会撞到「一键修复」。
#
# 命令表（每行一条，写进 C:\sd\sc_driver.cmd）：
#   TAB n            点第 n 个页签（0..4）
#   CLICK x y        按 TScmf 客户区坐标点一下
#   BTN 文字         在**所有可见窗口的子控件**里找标题含这段文字的按钮，点它的中心
#                    —— 「确定(K)」这种按钮不要猜坐标，直接按文字找
#   DUMP             把所有可见顶层窗口与它们的子控件（类名/标题/屏幕矩形）写进结果
#   WAIT 文字 超时ms  等某个标题含这段文字的窗口出现
#   KEY SendKeys串   发键（% = Alt，如 %r 就是 Alt+R）
#   FOCUS / SLEEP ms
$ErrorActionPreference = 'Continue'
Add-Type -AssemblyName System.Windows.Forms
if (-not ('SC' -as [type])) {
Add-Type -Language CSharp -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class SC {
    public delegate bool EnumProc(IntPtr h, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    public static List<IntPtr> Visible() {
        List<IntPtr> list = new List<IntPtr>();
        EnumWindows(delegate(IntPtr h, IntPtr lp) {
            if (IsWindowVisible(h)) list.Add(h);
            return true;
        }, IntPtr.Zero);
        return list;
    }
    public static IntPtr Find(string cls) {
        foreach (IntPtr h in Visible()) { if (ClassName(h) == cls) return h; }
        return IntPtr.Zero;
    }
    public static string ClassName(IntPtr h) {
        StringBuilder sb = new StringBuilder(512); GetClassName(h, sb, 512); return sb.ToString();
    }
    public static string Text(IntPtr h) {
        StringBuilder sb = new StringBuilder(1024); GetWindowTextW(h, sb, 1024); return sb.ToString();
    }
    // 递归找子控件：标题里含 needle 的第一个可见控件
    public static IntPtr FindChildByText(string needle) {
        IntPtr found = IntPtr.Zero;
        foreach (IntPtr top in Visible()) {
            if (found != IntPtr.Zero) break;
            EnumChildWindows(top, delegate(IntPtr h, IntPtr lp) {
                if (!IsWindowVisible(h)) return true;
                if (Text(h).IndexOf(needle, StringComparison.OrdinalIgnoreCase) >= 0) { found = h; return false; }
                return true;
            }, IntPtr.Zero);
        }
        return found;
    }
    public static IntPtr FindWindowByText(string needle) {
        foreach (IntPtr h in Visible()) {
            if (Text(h).IndexOf(needle, StringComparison.OrdinalIgnoreCase) >= 0) return h;
        }
        return IntPtr.Zero;
    }
    // 按类名找顶层窗口：SC 的确认框标题是 "AppMsgForm"（跟消息文字无关），
    // 想等「确认框出现」只能认类名 TAppMsgForm。
    public static IntPtr FindWindowByClass(string cls) {
        foreach (IntPtr h in Visible()) {
            if (ClassName(h).IndexOf(cls, StringComparison.OrdinalIgnoreCase) >= 0) return h;
        }
        return IntPtr.Zero;
    }
    public static string Describe(IntPtr h) {
        RECT r; GetWindowRect(h, out r);
        return ClassName(h) + " | " + Text(h) + " | " + r.Left + "," + r.Top + " " +
               (r.Right - r.Left) + "x" + (r.Bottom - r.Top);
    }
    public static List<string> DescribeTree(IntPtr top) {
        List<string> lines = new List<string>();
        lines.Add("TOP  " + Describe(top));
        EnumChildWindows(top, delegate(IntPtr h, IntPtr lp) {
            if (IsWindowVisible(h)) lines.Add("  CH " + Describe(h));
            return true;
        }, IntPtr.Zero);
        return lines;
    }
    public static void Click(int x, int y) {
        SetCursorPos(x, y);
        System.Threading.Thread.Sleep(120);
        mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
        mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
    }
    public static void ClickWindow(IntPtr h) {
        RECT r; GetWindowRect(h, out r);
        Click((r.Left + r.Right) / 2, (r.Top + r.Bottom) / 2);
    }
}
'@
}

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
    $head = $s.Split(' ', 2)[0].ToUpper()
    $rest = if ($s.Contains(' ')) { $s.Substring($s.IndexOf(' ') + 1) } else { '' }
    switch ($head) {
        'TAB' {
            $i = [int]$rest.Trim()
            $x = $ox + $tabs[$i][0]
            $y = $oy + $tabs[$i][1]
            [SC]::Click($x, $y)
            $log.Add("TAB $i -> $x,$y")
            Start-Sleep -Milliseconds 900
        }
        'CLICK' {
            $q = $rest.Split(' ')
            $x = $ox + [int]$q[0]
            $y = $oy + [int]$q[1]
            [SC]::Click($x, $y)
            $log.Add("CLICK $($q[0]),$($q[1]) -> $x,$y")
            Start-Sleep -Milliseconds 700
        }
        'BTN' {
            $needle = $rest.Trim()
            $btn = [SC]::FindChildByText($needle)
            if ($btn -eq [IntPtr]::Zero) {
                $log.Add("BTN $needle -> NOT_FOUND")
            } else {
                $log.Add("BTN $needle -> " + [SC]::Describe($btn))
                [SC]::ClickWindow($btn)
                Start-Sleep -Milliseconds 900
            }
        }
        'WAIT' {
            $q = $rest.Split(' ')
            $needle = $q[0]
            $limit = if ($q.Length -ge 2) { [int]$q[1] } else { 20000 }
            $sw = [Diagnostics.Stopwatch]::StartNew()
            $hit = [IntPtr]::Zero
            while ($sw.ElapsedMilliseconds -lt $limit) {
                $hit = [SC]::FindWindowByClass($needle)
                if ($hit -eq [IntPtr]::Zero) { $hit = [SC]::FindWindowByText($needle) }
                if ($hit -eq [IntPtr]::Zero) { $hit = [SC]::FindChildByText($needle) }
                if ($hit -ne [IntPtr]::Zero) { break }
                Start-Sleep -Milliseconds 400
            }
            if ($hit -eq [IntPtr]::Zero) {
                $log.Add("WAIT $needle -> TIMEOUT ${limit}ms")
            } else {
                $log.Add("WAIT $needle -> " + [SC]::Describe($hit))
            }
        }
        'KEY' {
            $keys = $rest.Trim()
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
        'DUMP' {
            foreach ($top in [SC]::Visible()) {
                foreach ($l in [SC]::DescribeTree($top)) { $log.Add("DUMP " + $l) }
            }
        }
        'SLEEP' { Start-Sleep -Milliseconds ([int]$rest.Trim()); $log.Add("SLEEP $($rest.Trim())") }
        default { $log.Add("SKIP $s") }
    }
}
$log.Add("FINAL_FOREGROUND " + [SC]::GetForegroundWindow())
$log | Out-File -Encoding utf8 $Out
