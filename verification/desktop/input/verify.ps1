$ErrorActionPreference = 'Stop'
$dest = Join-Path $PSScriptRoot '..\results'
if (Test-Path 'C:\SonoViewResults') { $dest = 'C:\SonoViewResults' }
$outBase = Join-Path $dest ("check-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory $outBase | Out-Null
Start-Transcript -Path "$outBase\report.txt" | Out-Null
try {
    $os = Get-ItemProperty 'HKLM:\Software\Microsoft\Windows NT\CurrentVersion'
    Write-Output "Windows $($os.EditionID) build $($os.CurrentBuild).$($os.UBR) $([IntPtr]::Size*8)-bit"
    if ([IntPtr]::Size -ne 8) { throw 'Run on 64-bit Windows' }
    foreach ($name in 'cl.exe','msbuild.exe','devenv.exe','cmake.exe','qmake.exe','vcpkg.exe','ninja.exe') {
        if (Get-Command $name -ErrorAction SilentlyContinue) { throw "Developer tool found: $name" }
    }
    foreach ($path in 'C:\Program Files\Microsoft Visual Studio','C:\Program Files (x86)\Microsoft Visual Studio','C:\Qt','C:\vcpkg','C:\Program Files (x86)\Windows Kits\10\bin','E:\SonoViewTools\VS2022') {
        if (Test-Path $path) { throw "Developer installation found: $path" }
    }
    if ($env:QT_PLUGIN_PATH -or $env:QTDIR -or $env:VCPKG_ROOT) { throw 'Developer environment found' }
    Write-Output 'PASS no known C++ or Qt development tools detected'
    $zip = Join-Path $PSScriptRoot 'SonoView-v1.0-win-x64.zip'
    $sha = (Get-FileHash -LiteralPath $zip).Hash
    $knownZipHashes = @(
        '78F735EBF78CF377D762603563FC0F6542B7FA9B97791E83A25367C43488EA68' # Published v1.0 release
        '940EFAEBFEF64C8CC8B65AD7E88552DB5A10D92EBAC8B0805A2CC362BC697282' # Local package with updated documentation
    )
    if ($sha -notin $knownZipHashes) { throw 'Unexpected release ZIP' }
    Write-Output "ZIP SHA-256 $sha"
    $temp = Join-Path $env:TEMP ("SonoView-" + [guid]::NewGuid().ToString("N"))
    Expand-Archive -LiteralPath $zip -DestinationPath $temp
    $folder = Join-Path $temp 'SonoView-v1.0-win-x64'
    $exe = Join-Path $folder 'sonoview.exe'
    if ((Get-FileHash $exe).Hash -ne '7C9CEF8F553C274681C1B2A275F9C1EAFD8121A7827D513EFB1E99D2C91B0D9A') { throw 'Unexpected EXE' }
    & "$PSScriptRoot\smoke.ps1" -Package $folder
    Write-Output 'PASS standalone EXE creates a Windows window, loads the DICOM and uses local DLLs'
    $env:QT_PLUGIN_PATH = "$PSScriptRoot\automation"
    $env:QT_QPA_PLATFORM = 'windows'
    $env:QT_SCALE_FACTOR = '1'
    foreach ($i in 1..3) {
        $out = (New-Item -ItemType Directory "$outBase\run$i").FullName
        $p = Start-Process -FilePath $exe -ArgumentList '-plugin sonoviewcheck' -WorkingDirectory $out -PassThru -WindowStyle Hidden
        $null = $p.Handle
        try {
            if (!$p.WaitForExit(60000)) { throw 'Application timeout' }
            Get-Content "$out\checks.txt"
            if ($p.ExitCode -ne 0) { throw "App exit $($p.ExitCode)" }
            if (!(Select-String -Path "$out\checks.txt" -Pattern '^PASS window close$' -Quiet)) { throw 'Incomplete checks' }
            if ((Get-FileHash "$out\result.csv").Hash -ne '59DBCD2185AFD0D145844CA07A95C270EEFA6478B104334FF88FF95BBA0DCF42') { throw 'Bad CSV' }
            Write-Output "PASS run $i, expected CSV hash, exit 0"
        } finally {
            if (!$p.HasExited) { $p.Kill() }
            $p.Dispose()
        }
    }
    'PASS' | Set-Content "$outBase\status.txt"
} catch {
    Write-Output $_.Exception.Message
    'FAIL' | Set-Content "$outBase\status.txt"
    exit 1
} finally {
    Stop-Transcript | Out-Null
}
