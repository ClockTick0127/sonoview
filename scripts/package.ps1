param(
    [Parameter(Mandatory)] [string]$Bin,
    [Parameter(Mandatory)] [string]$Qt,
    [Parameter(Mandatory)] [string]$Vcpkg,
    [Parameter(Mandatory)] [string]$Crt,
    [Parameter(Mandatory)] [string]$Output
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$target = Join-Path $Output 'SonoView-v1.0-win-x64'
if ((Test-Path $target) -or (Test-Path "$target.zip")) { throw 'Use a new output directory.' }
foreach ($dir in 'platforms','styles','imageformats','licenses','demo','docs') {
    New-Item -ItemType Directory -Path (Join-Path $target $dir) -Force | Out-Null
}
Copy-Item "$Bin\sonoview.exe" $target
foreach ($name in 'Core','Widgets','Gui','Concurrent') {
    Copy-Item "$Qt\bin\Qt6$name.dll" $target
}
foreach ($plugin in 'platforms\qwindows.dll','imageformats\qjpeg.dll','styles\qmodernwindowsstyle.dll') {
    Copy-Item "$Qt\plugins\$plugin" "$target\$plugin"
}
@('[Paths]', 'Prefix=.', 'Plugins=.') | Set-Content "$target\qt.conf" -Encoding ascii
foreach ($name in 'dcmdata','ofstd','oflog','oficonv','libz','opencv_core4','opencv_imgproc4') {
    Copy-Item "$Vcpkg\bin\$name.dll" $target
}
Copy-Item "$Crt\*.dll" $target
foreach ($lib in 'dcmtk','opencv4','zlib') {
    Copy-Item "$Vcpkg\share\$lib\copyright" "$target\licenses\$lib.txt"
}
Copy-Item "$Qt\sbom\qtbase-6.8.3.spdx" "$target\licenses"
Copy-Item "$root\licenses\*.txt" "$target\licenses"
Copy-Item "$root\README.md" $target
Copy-Item "$root\docs\PROGRESS.md","$root\docs\DEMO.md","$root\docs\viewer.png" "$target\docs"
# Generate only the synthetic sample and reference results, never scan local DICOM archives.
$oldPath = $env:PATH
$oldDemo = $env:SONOVIEW_DEMO
try {
    $env:PATH = "$Qt\bin;$Vcpkg\bin;$oldPath"
    $env:SONOVIEW_DEMO = (Resolve-Path "$target\demo").Path
    & "$Bin\sonoview-viewer-tests.exe" demoFiles -platform windows -o -,txt
    if ($LASTEXITCODE -ne 0) { throw 'Demo generation failed.' }
} finally {
    $env:PATH = $oldPath
    $env:SONOVIEW_DEMO = $oldDemo
}
Compress-Archive -Path $target -DestinationPath "$target.zip" -CompressionLevel Optimal
Get-FileHash "$target.zip" -Algorithm SHA256
