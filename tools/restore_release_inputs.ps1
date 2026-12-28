[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$RuntimeDir,
    [string]$BuildDir = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build'),
    [switch]$CompatibleCodecs
)
# Seed only optional Windows Release build inputs from an installed or extracted matching Setup.
# Never restore an old main executable, generated CMake projects, object files or user settings.
$ErrorActionPreference = 'Stop'
$runtime = (Get-Item -LiteralPath $RuntimeDir).FullName
$root = Split-Path -Parent $PSScriptRoot
$expected = [regex]::Match((Get-Content -Raw -LiteralPath "$root/CMakeLists.txt"), 'project\(SDRX VERSION ([\d.]+)').Groups[1].Value
$inputVersion = (Get-Item -LiteralPath "$runtime/sdrx.exe").VersionInfo.ProductVersion
$compatible = $CompatibleCodecs -and $expected -eq '2.5.0' -and $inputVersion -eq '2.4.0'
if (!$expected -or ($inputVersion -ne $expected -and !$compatible)) {
    throw "Supply a complete SDRX $expected runtime"
}
if ($compatible) { Write-Output "Using $inputVersion driver and codec inputs for $expected." }
function Copy-Input([string]$from, [string]$to) {
    $src = Join-Path $runtime $from
    $dst = Join-Path $BuildDir $to
    if (!(Test-Path -LiteralPath $src -PathType Leaf)) { throw "Missing release input: $src" }
    if (Test-Path -LiteralPath $dst) {
        throw "Use a clean build directory. Refusing to overwrite $dst"
    } else {
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent $dst))
        Copy-Item -LiteralPath $src -Destination $dst
    }
}
function Copy-Tree([string]$from, [string]$to) {
    $source = (Get-Item -LiteralPath (Join-Path $runtime $from)).FullName
    foreach ($f in Get-ChildItem -LiteralPath $source -Recurse -File) {
        $relative = $f.FullName.Substring($source.Length+1)
        Copy-Input (Join-Path $from $relative) (Join-Path $to $relative)
    }
}
Copy-Tree 'receivers' 'receiver-codecs'
Copy-Tree 'lib/SoapySDR' 'bin/lib/SoapySDR'
foreach ($file in 'rtlsdr.dll','libusb-1.0.dll') { Copy-Input $file "bin/Release/$file" }
Copy-Input 'libliquid.dll' 'liquid/install/bin/libliquid.dll'
Copy-Input 'licenses/liquid-dsp/LICENSE' 'liquid/install/share/liquid-dsp/LICENSE'
Copy-Input 'libcodec2.dll' 'native-codec2-bin/src/libcodec2.dll'
Copy-Input 'sdrx_dvoice.dll' 'native-voice-bin/sdrx_dvoice.dll'
Copy-Input 'sdrx_opus.dll' 'angel-audio/Release/opus.dll'
Copy-Input 'sdrx_dab.dll' 'broadcast-dab/sdrx_dab.dll'
foreach ($name in 'eti','drm','terrestrial') { Copy-Input "sdrx_$name.dll" "$name-target/release/sdrx_$name.dll" }
foreach ($file in 'sdrx_dvbs_rx.exe','sdrx_dvbs_tx.exe','sdrx_dvbs2_rx.exe','sdrx_dvbs2_tx.exe') { Copy-Input $file "dvb-modem/$file" }
foreach ($file in 'Qt6Multimedia.dll','Qt6MultimediaQuick.dll','avcodec-61.dll','avformat-61.dll','avutil-59.dll','swscale-8.dll','swresample-5.dll') {
    Copy-Input $file "qt-media/bin/$file"
}
Copy-Tree 'multimedia' 'qt-media/plugins/multimedia'
Copy-Tree 'qml/QtMultimedia' 'qt-media/qml/QtMultimedia'
Copy-Tree 'licenses/qt-media' 'qt-media/sbom'
Write-Output "Windows Release inputs restored to $BuildDir. Configure the Release build next."
