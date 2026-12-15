param(
    [Parameter(Mandatory)] [string]$Package,
    [string]$Cases
)
$ErrorActionPreference = 'Stop'
$Package = (Resolve-Path $Package).Path
$images = @(Get-Item "$Package\demo\grid.dcm")
if ($Cases) { $images += @(Get-ChildItem -File -Path $Cases -Filter '0-*.dcm') }
# The production executable sets its title only after decoding the image.
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class ViewerSmoke {
    delegate bool Callback(IntPtr hwnd, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumWindows(Callback cb, IntPtr data);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr hwnd, StringBuilder s, int n);
    public static IntPtr Find(uint pid, string title) {
        IntPtr result = IntPtr.Zero;
        EnumWindows(delegate(IntPtr h, IntPtr data) {
            uint id;
            GetWindowThreadProcessId(h, out id);
            if(id != pid) return true;
            var s = new StringBuilder(1024);
            GetWindowText(h, s, s.Capacity);
            if(s.ToString() != title) return true;
            result = h;
            return false;
        }, IntPtr.Zero);
        return result;
    }
}
"@
$variables = 'PATH','QT_PLUGIN_PATH','QT_QPA_PLATFORM','QT_QPA_PLATFORM_PLUGIN_PATH','QTDIR'
$old = @{}
foreach ($key in $variables) {
    $old[$key] = [Environment]::GetEnvironmentVariable($key)
    [Environment]::SetEnvironmentVariable($key, $null)
}
try {
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($file in $images) {
        $app = Start-Process "$Package\sonoview.exe" -WorkingDirectory $Package -WindowStyle Hidden -PassThru -ArgumentList ('-qwindowgeometry 900x650+25000+25000 "' + $file.FullName + '"')
        try {
            $null = $app.Handle
            $watch = [Diagnostics.Stopwatch]::StartNew()
            do {
                Start-Sleep -Milliseconds 50
                $handle = [ViewerSmoke]::Find($app.Id, "#1 $($file.Name) - SonoView")
            } while ($handle -eq [IntPtr]::Zero -and !$app.HasExited -and $watch.ElapsedMilliseconds -lt 5000)
            if ($handle -eq [IntPtr]::Zero -or $app.HasExited) { throw "Failed to display $($file.Name), exit $($app.ExitCode)" }
            $loaded = @($app.Modules | Where-Object ModuleName -eq "qwindows.dll")
            if ($loaded.Count -ne 1) { throw "Windows platform plugin missing" }
            foreach ($m in $app.Modules) {
                if ($m.ModuleName -match '^(Qt6|opencv|dcmdata|ofstd|oficonv|oflog|libz|qwindows|qjpeg|qmodernwindowsstyle|msvcp140|vcruntime140|concrt140)' -and
                    !$m.FileName.StartsWith("$Package\", [StringComparison]::OrdinalIgnoreCase)) {
                    throw "External runtime: $($m.FileName)"
                }
            }
        } finally {
            # A hidden window has no interactive close. Dispose only this test process.
            if (!$app.HasExited) {
                try { $app.Kill() } catch { if (!$app.HasExited) { throw } }
                $app.WaitForExit()
            }
            $app.Dispose()
        }
    }
    "Loaded $($images.Count) images using packaged runtimes."
} finally {
    foreach ($key in $variables) { [Environment]::SetEnvironmentVariable($key, $old[$key]) }
}
