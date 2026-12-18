param(
    [ValidateRange(5,86400)][int]$Seconds = 600,
    [ValidateSet('full','dialogs','filters','pixels','confirm')][string]$Mode = 'full',
    [Parameter(Mandatory)][string]$Zip,
    [Parameter(Mandatory)][string]$Qt,
    [Parameter(Mandatory)][string]$VS
)
$ErrorActionPreference = 'Stop'
if ((Get-FileHash $Zip).Hash -ne '78f735ebf78cf377d762603563fc0f6542b7fa9b97791e83a25367c43488ea68') {
    throw 'Use the original published v1.0 archive'
}
$work = Join-Path $env:TEMP ("sv-" + [guid]::NewGuid().ToString('N').Substring(0,10))
$run = Join-Path "$PSScriptRoot\results" ("$Mode-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Path "$work\automation\generic" | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path $Zip).Path,$work)
$exe = "$work\SonoView-v1.0-win-x64\sonoview.exe"
if ((Get-FileHash $exe).Hash -ne '7C9CEF8F553C274681C1B2A275F9C1EAFD8121A7827D513EFB1E99D2C91B0D9A') {
    throw 'Unexpected EXE'
}
Copy-Item "$PSScriptRoot\check.cpp","$PSScriptRoot\keys.json" $work
Copy-Item "$Qt\plugins\platforms\qoffscreen.dll" "$work\SonoView-v1.0-win-x64\platforms"
@"
@echo off
call "$VS\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || exit /b 1
"$Qt\bin\moc.exe" -I"$Qt\include" -I"$Qt\include\QtCore" -I"$Qt\include\QtWidgets" -I"$Qt\include\QtGui" check.cpp -o check.moc || exit /b 1
cl /nologo /O2 /MD /std:c++17 /EHsc /permissive- /utf-8 /Zc:__cplusplus /LD /DNOMINMAX /DQT_NO_DEBUG /I"$Qt\include" /I"$Qt\include\QtCore" /I"$Qt\include\QtWidgets" /I"$Qt\include\QtGui" check.cpp /link /LIBPATH:"$Qt\lib" Qt6Core.lib Qt6Gui.lib Qt6Widgets.lib Psapi.lib /OUT:automation\generic\sonoviewcheck.dll
"@ | Set-Content "$work\compile.cmd" -Encoding Ascii
Push-Location $work
try {
    & .\compile.cmd
    if ($LASTEXITCODE -ne 0) { throw 'Plugin build failed' }
} finally { Pop-Location }
New-Item -ItemType Directory -Path $run | Out-Null
$settings = @{QT_PLUGIN_PATH="$work\automation"; QT_QPA_PLATFORM='offscreen'; QT_SCALE_FACTOR='1'; SOAK_SECONDS="$Seconds"; SOAK_MODE=$Mode}
$previous = @{}
foreach ($k in $settings.Keys) {
    $previous[$k] = [Environment]::GetEnvironmentVariable($k)
    [Environment]::SetEnvironmentVariable($k,$settings[$k])
}
try {
    $p = Start-Process -FilePath $exe -ArgumentList '-plugin sonoviewcheck' -WorkingDirectory $run -WindowStyle Hidden -PassThru
    $null = $p.Handle
    "PID=$($p.Id) seconds=$Seconds run=$run"
    $timer = [Diagnostics.Stopwatch]::StartNew()
    'ms,private_bytes,working_set,handles,threads' | Set-Content "$run\process.csv" -Encoding ascii
    while (!$p.WaitForExit(1000)) {
        $p.Refresh()
        if ($p.HasExited) { break }
        "$($timer.ElapsedMilliseconds),$($p.PrivateMemorySize64),$($p.WorkingSet64),$($p.HandleCount),$($p.Threads.Count)" | Add-Content "$run\process.csv" -Encoding ascii
        if ($timer.Elapsed.TotalSeconds -gt ($Seconds + 45) -or ($timer.Elapsed.TotalSeconds -gt 20 -and !(Test-Path "$run\cycles.csv"))) {
            throw 'Timed out'
        }
    }
    Get-Content "$run\checks.txt"
    if ($p.ExitCode -ne 0 -or !(Select-String -Path "$run\checks.txt" -Pattern '^PASS window close$' -Quiet)) { throw 'Test incomplete' }
    "PASS exit 0, PID $($p.Id), requested $Seconds seconds" | Set-Content "$run\status.txt" -Encoding ascii
} finally {
    if ($p) {
        if (!$p.HasExited) { $p.Kill() }
        $p.Dispose()
    }
    foreach ($k in $settings.Keys) { [Environment]::SetEnvironmentVariable($k,$previous[$k]) }
}
