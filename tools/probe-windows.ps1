# Enumerate all top-level windows and dump attributes for diagnosis.
# Read-only. Does not touch target windows.
param(
    [string]$Filter = "",
    [switch]$All
)

Add-Type -Language CSharp @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public class Win32Probe
{
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hWnd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern IntPtr GetWindowLongPtrW(IntPtr hWnd, int idx);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr hWnd, uint cmd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr hWnd);
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr hWnd, int attr, out int val, int size);
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr hWnd, int attr, out RECT val, int size);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left, Top, Right, Bottom; }

    public class WinInfo
    {
        public IntPtr Hwnd;
        public string Title;
        public string ClassName;
        public uint Pid;
        public string ProcName;
        public long Style;
        public long ExStyle;
        public bool Visible;
        public bool Minimized;
        public IntPtr Owner;
        public IntPtr Parent;
        public RECT Rect;
        public int Cloaked;
        public RECT Frame;
    }

    public static List<WinInfo> List()
    {
        var list = new List<WinInfo>();
        EnumWindows((h, l) =>
        {
            var wi = Describe(h);
            if (wi != null) list.Add(wi);
            return true;
        }, IntPtr.Zero);
        return list;
    }

    public static WinInfo Describe(IntPtr h)
    {
        var wi = new WinInfo();
        wi.Hwnd = h;
        var sb = new StringBuilder(512);
        GetWindowTextW(h, sb, 512); wi.Title = sb.ToString();
        sb.Clear();
        GetClassNameW(h, sb, 256); wi.ClassName = sb.ToString();
        uint pid; GetWindowThreadProcessId(h, out pid); wi.Pid = pid;
        try { wi.ProcName = System.Diagnostics.Process.GetProcessById((int)pid).ProcessName + ".exe"; }
        catch { wi.ProcName = "?"; }
        wi.Style = GetWindowLongPtrW(h, -16).ToInt64();
        wi.ExStyle = GetWindowLongPtrW(h, -20).ToInt64();
        wi.Visible = IsWindowVisible(h);
        wi.Minimized = IsIconic(h);
        wi.Owner = GetWindow(h, 4);   // GW_OWNER
        wi.Parent = GetParent(h);
        RECT r; GetWindowRect(h, out r); wi.Rect = r;
        RECT f;
        if (DwmGetWindowAttribute(h, 9, out f, Marshal.SizeOf(typeof(RECT))) == 0) wi.Frame = f;
        else wi.Frame = r;
        int c;
        wi.Cloaked = (DwmGetWindowAttribute(h, 14, out c, 4) == 0) ? c : -1;
        return wi;
    }
}
'@

$wins = [Win32Probe]::List()

function Show-Win($w) {
    $ex = '0x{0:X}' -f $w.ExStyle
    $st = '0x{0:X}' -f $w.Style
    $flags = @()
    if ($w.ExStyle -band 0x80)     { $flags += 'WS_EX_TOOLWINDOW' }
    if ($w.ExStyle -band 0x40000)  { $flags += 'WS_EX_APPWINDOW' }
    if ($w.ExStyle -band 0x8)      { $flags += 'WS_EX_TOPMOST' }
    if ($w.ExStyle -band 0x08000000){ $flags += 'WS_EX_NOACTIVATE' }
    if ($w.Style -band 0x40000000) { $flags += 'WS_CHILD' }
    if ($w.Style -band 0x10000000) { $flags += 'WS_VISIBLE' }
    [pscustomobject]@{
        HWND      = ('0x{0:X}' -f $w.Hwnd.ToInt64())
        PID       = $w.Pid
        Process   = $w.ProcName
        Title     = $w.Title
        Class     = $w.ClassName
        Style     = $st
        ExStyle   = $ex
        Flags     = ($flags -join ',')
        Visible   = $w.Visible
        Minimized = $w.Minimized
        Cloaked   = $w.Cloaked
        Size      = "$($w.Rect.Right - $w.Rect.Left)x$($w.Rect.Bottom - $w.Rect.Top)"
        FrameSize = "$($w.Frame.Right - $w.Frame.Left)x$($w.Frame.Bottom - $w.Frame.Top)"
        Owner     = ('0x{0:X}' -f $w.Owner.ToInt64())
        Parent    = ('0x{0:X}' -f $w.Parent.ToInt64())
    }
}

if ($Filter -ne "") {
    $wins = $wins | Where-Object { $_.ClassName -like $Filter -or $_.Title -like $Filter -or $_.ProcName -like $Filter }
}

if ($All) {
    $wins | ForEach-Object { Show-Win $_ } | Format-List
} else {
    $wins | Where-Object { $_.Title -ne "" -or ($_.ExStyle -band 0x80) } | ForEach-Object { Show-Win $_ } |
        Format-Table HWND, PID, Process, Class, ExStyle, Visible, Cloaked, Size, Title -AutoSize
}
