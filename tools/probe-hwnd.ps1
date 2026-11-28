# Describe a specific HWND, walk its owner/child chain. Read-only.
param(
    [Parameter(Mandatory=$true)][string]$Hwnd,
    [int]$ChildDepth = 2
)

Add-Type -Language CSharp @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public class W32
{
    public delegate bool EnumProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr hWnd);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern IntPtr GetWindowLongPtrW(IntPtr h, int idx);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr lp);
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int attr, out int v, int sz);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    public static string Txt(IntPtr h) { var sb = new StringBuilder(512); GetWindowTextW(h, sb, 512); return sb.ToString(); }
    public static string Cls(IntPtr h) { var sb = new StringBuilder(256); GetClassNameW(h, sb, 256); return sb.ToString(); }
    public static long Style(IntPtr h) { return GetWindowLongPtrW(h, -16).ToInt64(); }
    public static long ExStyle(IntPtr h) { return GetWindowLongPtrW(h, -20).ToInt64(); }
    public static string Proc(IntPtr h) {
        uint pid; GetWindowThreadProcessId(h, out pid);
        try { return System.Diagnostics.Process.GetProcessById((int)pid).ProcessName + ".exe(" + pid + ")"; }
        catch { return "?(" + pid + ")"; }
    }
    public static int Cloaked(IntPtr h) { int v; return DwmGetWindowAttribute(h, 14, out v, 4) == 0 ? v : -1; }
}

public class Node {
    public IntPtr H; public int Depth; public List<Node> Kids = new List<Node>();
}
'@

function ParseHwnd($s) {
    if ($s -match '^0[xX]') { return [IntPtr][int64]([Convert]::ToInt64($s.Substring(2), 16)) }
    return [IntPtr][int64]$s
}

$target = ParseHwnd $Hwnd

function Describe($h) {
    $r = New-Object W32+RECT
    [void][W32]::GetWindowRect($h, [ref]$r)
    $ex = [W32]::ExStyle($h); $st = [W32]::Style($h)
    $f = @()
    if ($ex -band 0x80) { $f += 'TOOLWINDOW' }
    if ($ex -band 0x40000) { $f += 'APPWINDOW' }
    if ($ex -band 0x8) { $f += 'TOPMOST' }
    if ($ex -band 0x100) { $f += 'WINDOWEDGE' }
    if ($ex -band 0x200) { $f += 'CLIENTEDGE' }
    if ($ex -band 0x8000000) { $f += 'NOACTIVATE' }
    if ($ex -band 0x20) { $f += 'TRANSPARENT' }
    if ($st -band 0x40000000) { $f += 'CHILD' }
    if ($st -band 0x10000000) { $f += 'VISIBLE' }
    if ($st -band 0x8000000) { $f += 'DISABLED' }
    [pscustomobject]@{
        HWND = ('0x{0:X}' -f $h.ToInt64())
        Exists = [W32]::IsWindow($h)
        Process = [W32]::Proc($h)
        Class = [W32]::Cls($h)
        Title = [W32]::Txt($h)
        Style = ('0x{0:X8}' -f $st)
        ExStyle = ('0x{0:X8}' -f $ex)
        Flags = ($f -join ',')
        Visible = [W32]::IsWindowVisible($h)
        Cloaked = [W32]::Cloaked($h)
        Rect = "$($r.Left),$($r.Top) $($r.Right - $r.Left)x$($r.Bottom - $r.Top)"
        Owner = ('0x{0:X}' -f ([W32]::GetWindow($h, 4)).ToInt64())
        GetParent = ('0x{0:X}' -f ([W32]::GetParent($h)).ToInt64())
    }
}

"===== TARGET ====="
Describe $target | Format-List

"===== OWNER CHAIN ====="
$h = [W32]::GetWindow($target, 4)
$guard = 0
while ($h -ne [IntPtr]::Zero -and $guard -lt 8) {
    "--- owner level $guard ---"
    Describe $h | Format-List
    $h = [W32]::GetWindow($h, 4)
    $guard++
}

"===== CHILDREN (depth $ChildDepth) ====="
$root = New-Object Node
$root.H = $target
$root.Depth = 0
$stack = New-Object System.Collections.Stack
$stack.Push($root)
$flat = @()
while ($stack.Count -gt 0) {
    $n = $stack.Pop()
    $flat += $n
    if ($n.Depth -ge $ChildDepth) { continue }
    $kids = New-Object System.Collections.ArrayList
    $cb = [W32+EnumProc]{
        param($c, $l)
        $k = New-Object Node
        $k.H = $c; $k.Depth = $n.Depth + 1
        [void]$kids.Add($k)
        return $true
    }
    # direct children only: EnumChildWindows is recursive, so filter by GetParent
    [void][W32]::EnumChildWindows($n.H, $cb, [IntPtr]::Zero)
    foreach ($k in $kids) { if ([W32]::GetParent($k.H) -eq $n.H) { $stack.Push($k) } }
}
foreach ($n in $flat) {
    $pad = '  ' * $n.Depth
    $d = Describe $n.H
    "$pad$($d.HWND)  $($d.Class)  [$($d.Process)]  vis=$($d.Visible)  $($d.Rect)  '$($d.Title)'"
}
