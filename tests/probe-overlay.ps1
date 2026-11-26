$ErrorActionPreference = 'Stop'
Add-Type -Namespace Test -Name MpcVisual -MemberDefinition @'
    public delegate bool Visitor(IntPtr window, IntPtr data);
    [DllImport("user32.dll")] public static extern bool EnumWindows(Visitor visit, IntPtr data);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr window, int index);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr window, System.Text.StringBuilder name, int size);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int left, top, right, bottom; }
'@

[void][Test.MpcVisual]::SetThreadDpiAwarenessContext([IntPtr](-4))
$visuals = [Collections.Generic.List[object]]::new()
$visit = [Test.MpcVisual+Visitor] {
    param([IntPtr]$handle, [IntPtr]$target)
    $owner = [uint32]0
    [void][Test.MpcVisual]::GetWindowThreadProcessId($handle, [ref]$owner)
    if ($owner -ne $target.ToInt64()) { return $true }
    $name = [Text.StringBuilder]::new(100)
    [void][Test.MpcVisual]::GetClassName($handle, $name, $name.Capacity)
    if ($name.ToString() -notin @('WindowsMcpActivityBorder', 'WindowsMcpActivityPointer')) { return $true }
    $rect = New-Object Test.MpcVisual+Rect
    [void][Test.MpcVisual]::GetWindowRect($handle, [ref]$rect)
    $visuals.Add(@{
        kind = $name.ToString()
        visible = [Test.MpcVisual]::IsWindowVisible($handle)
        style = [Test.MpcVisual]::GetWindowLong($handle, -20)
        x = $rect.left
        y = $rect.top
        width = $rect.right - $rect.left
        height = $rect.bottom - $rect.top
    })
    return $true
}
[void][Test.MpcVisual]::EnumWindows($visit, [IntPtr]([long]$env:WINDOWS_MCP_TEST_PROCESS))
ConvertTo-Json -InputObject @($visuals.ToArray()) -Compress
