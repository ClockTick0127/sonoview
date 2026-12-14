$ErrorActionPreference = 'Stop'
$os = Get-ItemProperty 'HKLM:\Software\Microsoft\Windows NT\CurrentVersion'
Write-Output "OS $($os.ProductName) $($os.CurrentBuild).$($os.UBR), $([IntPtr]::Size*8)-bit"
foreach ($name in 'cl.exe','msbuild.exe','devenv.exe','cmake.exe','qmake.exe','vcpkg.exe','ninja.exe') {
    if (Get-Command $name -ErrorAction SilentlyContinue) { throw "Unexpected tool: $name" }
}
foreach ($path in 'C:\Program Files\Microsoft Visual Studio','C:\Program Files (x86)\Microsoft Visual Studio','C:\Qt','C:\vcpkg','C:\Program Files (x86)\Windows Kits\10\bin') {
    if (Test-Path $path) { throw "Unexpected developer installation: $path" }
}
if ($env:QT_PLUGIN_PATH -or $env:QTDIR) { throw 'Unexpected Qt environment' }
Write-Output 'PASS no Visual Studio, C++ build tools, CMake, Qt SDK or vcpkg detected'
$hash = (Get-FileHash C:\input\release.zip).Hash
if ($hash -ne '78F735EBF78CF377D762603563FC0F6542B7FA9B97791E83A25367C43488EA68') { throw 'Bad ZIP' }
Write-Output "Verified ZIP SHA-256 $hash"
Expand-Archive C:\input\release.zip C:\unpacked
$dir = 'C:\unpacked\SonoView-v1.0-win-x64'
$exe = "$dir\sonoview.exe"
if ((Get-FileHash $exe).Hash -ne '7C9CEF8F553C274681C1B2A275F9C1EAFD8121A7827D513EFB1E99D2C91B0D9A') { throw 'EXE changed' }
# First run is uninstrumented. The release must load its own dependencies.
$native = $false
try {
    & C:\input\smoke.ps1 -Package $dir
    Write-Output 'PASS unmodified standalone EXE, DICOM and runtime locations'
    $native = $true
} catch {
    Write-Output "NATIVE FAIL: $_"
}
# A separate Qt generic plugin drives widgets only in the next three processes.
New-Item -ItemType Directory 'C:\checks' | Out-Null
Copy-Item 'C:\input\automation' 'C:\checks\automation' -Recurse
$env:QT_PLUGIN_PATH = 'C:\checks\automation'
$env:QT_QPA_PLATFORM = if ($native) { 'windows' } else { 'offscreen' }
Write-Output "Testing Qt platform $env:QT_QPA_PLATFORM"
$env:QT_FORCE_STDERR_LOGGING = '1'
$env:QT_DEBUG_PLUGINS = '1'
$env:QT_SCALE_FACTOR = '1'
foreach ($i in 1..3) {
    $out = (New-Item -ItemType Directory "C:\checks\run$i").FullName
    $p = Start-Process -WindowStyle Hidden -FilePath $exe -WorkingDirectory $out -ArgumentList '-plugin sonoviewcheck' -RedirectStandardError "$out\qt.log" -PassThru
    $null = $p.Handle
    try {
        $finished = $p.WaitForExit(60000)
        if (Test-Path "$out\checks.txt") { Get-Content "$out\checks.txt" }
        if (!$finished -or $p.ExitCode -ne 0) { Get-Content "$out\qt.log" -Tail 65 }
        if (!$finished) { throw 'Timed out waiting for the app to close' }
        if ($p.ExitCode -ne 0) { throw "App exit $($p.ExitCode)" }
        if (!(Select-String -Path "$out\checks.txt" -SimpleMatch 'PASS window close' -Quiet)) { throw 'Incomplete automation' }
        if ((Get-FileHash "$out\result.csv").Hash -ne '59DBCD2185AFD0D145844CA07A95C270EEFA6478B104334FF88FF95BBA0DCF42') { throw 'Bad CSV' }
        Write-Output "PASS run $i, expected CSV hash, exit 0"
    } finally {
        if (!$p.HasExited) { $p.Kill() }
        $p.Dispose()
        Copy-Item $out C:\output -Recurse
    }
}
if (!$native) {throw 'Native startup failed, only offscreen results apply'}
