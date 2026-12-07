[CmdletBinding()]
param([string]$MingwBin = 'D:/mingw64/bin')

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$sourceRoot = Join-Path $root 'build/native-voice-src'
$buildDir = Join-Path $root 'build/native-voice-bin'
$cmake = (Get-Item -LiteralPath (Join-Path $MingwBin 'cmake.exe')).FullName

function Get-PinnedSource([string]$Name, [string]$Repository, [string]$Revision) {
    $dir = Join-Path $sourceRoot $Name
    if (!(Test-Path -LiteralPath $dir)) {
        git init --quiet $dir
        if ($LASTEXITCODE) { throw "Cannot initialize $dir" }
    }
    if (!(Test-Path -LiteralPath (Join-Path $dir '.git'))) { throw "Expected a Git checkout at $dir" }
    $current = git -C $dir rev-parse --verify --quiet HEAD
    if ($current -and $current -ne $Revision) { throw "Unexpected $Name revision in $dir" }
    if (!$current) {
        git -C $dir -c http.version=HTTP/1.1 fetch --depth 1 --no-tags $Repository $Revision
        if ($LASTEXITCODE) { throw "Cannot fetch $Name at $Revision" }
        git -C $dir checkout --quiet --detach $Revision
        if ($LASTEXITCODE) { throw "Cannot check out $Name" }
    }
    $resolved = git -C $dir rev-parse HEAD
    if ($LASTEXITCODE -or $resolved -ne $Revision) { throw "Cannot verify $Name revision" }
    $changes = git -C $dir status --porcelain --untracked-files=all
    if ($LASTEXITCODE -or $changes) { throw "Expected a clean $Name checkout at $dir" }
    return $dir
}

$dsd = Get-PinnedSource 'dsdcc' 'https://github.com/f4exb/dsdcc.git' 'f27b32d2df131ae3a376fe72d3fb880ae1f9ede1'
$mbe = Get-PinnedSource 'mbelib' 'https://github.com/szechyjs/mbelib.git' '9a04ed5c78176a9965f3d43f7aa1b1f5330e771f'
$m17 = Get-PinnedSource 'libm17' 'https://github.com/M17-Project/libm17.git' '49c3010ab180108286178051be882947ecc14e74'
& $cmake -S (Join-Path $root 'cmake/voice-codecs') -B $buildDir -G Ninja '-DCMAKE_BUILD_TYPE=Release' `
    "-DCMAKE_C_COMPILER=$MingwBin/gcc.exe" "-DCMAKE_CXX_COMPILER=$MingwBin/g++.exe" "-DCMAKE_MAKE_PROGRAM=$MingwBin/ninja.exe" `
    "-DDSD_SOURCE=$dsd" "-DMBE_SOURCE=$mbe" "-DM17_SOURCE=$m17"
if ($LASTEXITCODE) { throw 'Voice codec configuration failed' }
& $cmake --build $buildDir --target sdrx_dvoice --parallel 8
if ($LASTEXITCODE) { throw 'Voice codec build failed' }
