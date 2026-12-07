param(
    [string]$MingwBin = 'D:/mingw64/bin',
    [string]$BuildDirectory = ''
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
if (-not $BuildDirectory) { $BuildDirectory = Join-Path $projectRoot 'build/liquid' }
$BuildDirectory = [System.IO.Path]::GetFullPath($BuildDirectory)
$sourceDirectory = Join-Path $BuildDirectory 'source'
$binaryDirectory = Join-Path $BuildDirectory 'binary'
$installDirectory = Join-Path $BuildDirectory 'install'
$revision = '10041f70cebbe3b97887e75bb41e48b73dda1b23' # liquid-dsp v1.8.3
$cmakeExe = Join-Path $MingwBin 'cmake.exe'
$gccExe = Join-Path $MingwBin 'gcc.exe'
$gxxExe = Join-Path $MingwBin 'g++.exe'
$makeExe = Join-Path $MingwBin 'mingw32-make.exe'
foreach ($tool in @($cmakeExe, $gccExe, $gxxExe, $makeExe)) {
    if (-not (Test-Path -LiteralPath $tool)) { throw "Missing build tool: $tool" }
}
if (-not (Test-Path -LiteralPath $sourceDirectory)) {
    New-Item -ItemType Directory -Force -Path $BuildDirectory | Out-Null
    & git clone --depth 1 --branch v1.8.3 https://github.com/jgaeddert/liquid-dsp.git $sourceDirectory
    if ($LASTEXITCODE) { throw 'Could not download liquid-dsp' }
}
$actualRevision = & git -C $sourceDirectory rev-parse HEAD
if ($LASTEXITCODE -or $actualRevision -ne $revision) { throw 'Unexpected liquid-dsp revision; use an empty build directory' }

# The upstream build is POSIX-oriented. Replace only its timer implementation
# and omit the explicit libc link, which MinGW provides through its CRT.
Copy-Item -LiteralPath (Join-Path $projectRoot 'cmake/liquid-windows-timer.c') -Destination (Join-Path $sourceDirectory 'src/core/src/timer.c') -Force
$cmakeFile = Join-Path $sourceDirectory 'CMakeLists.txt'
$cmakeText = [System.IO.File]::ReadAllText($cmakeFile)
$cmakeText = $cmakeText.Replace('target_link_libraries(${target} c m)', 'target_link_libraries(${target} m)')
[System.IO.File]::WriteAllText($cmakeFile, $cmakeText)

& $cmakeExe -S $sourceDirectory -B $binaryDirectory -G 'MinGW Makefiles' "-DCMAKE_C_COMPILER=$gccExe" "-DCMAKE_CXX_COMPILER=$gxxExe" "-DCMAKE_MAKE_PROGRAM=$makeExe" "-DCMAKE_INSTALL_PREFIX=$installDirectory" -DBUILD_EXAMPLES=OFF -DBUILD_AUTOTESTS=OFF -DBUILD_BENCHMARKS=OFF -DBUILD_SHARED_LIBS=ON -DBUILD_STATIC_LIBS=OFF -DENABLE_SIMD=OFF -DFIND_FFTW=OFF -DFIND_THREADS=OFF -DENABLE_LOGGING=OFF -DENABLE_TIMESTAMPS=OFF '-DCMAKE_SHARED_LINKER_FLAGS=-static-libgcc'
if ($LASTEXITCODE) { throw 'liquid-dsp configuration failed' }
& $cmakeExe --build $binaryDirectory --parallel 8
if ($LASTEXITCODE) { throw 'liquid-dsp build failed' }
& $cmakeExe --install $binaryDirectory
if ($LASTEXITCODE) { throw 'liquid-dsp install failed' }
$licenseDirectory = Join-Path $installDirectory 'share/liquid-dsp'
New-Item -ItemType Directory -Force -Path $licenseDirectory | Out-Null
Copy-Item -LiteralPath (Join-Path $sourceDirectory 'LICENSE') -Destination (Join-Path $licenseDirectory 'LICENSE') -Force
Write-Output "liquid-dsp built in $installDirectory. Configure SDRX with -DSDRX_LIQUID_DLL=$installDirectory/bin/libliquid.dll"
