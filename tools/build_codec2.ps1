param([string]$MingwBin = 'D:/mingw64/bin')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$src = Join-Path $root 'build/native-codec2-src'
$bin = Join-Path $root 'build/native-codec2-bin'
if (!(Test-Path -LiteralPath $src)) {
    git clone --branch 1.2.0 --depth 1 https://github.com/drowe67/codec2.git $src
    if ($LASTEXITCODE) { throw 'Codec2 checkout failed' }
}
if ((git -C $src rev-parse HEAD) -ne '06d4c11e699b0351765f10398abb4f663a984f36') { throw 'Unexpected Codec2 revision' }
& "$MingwBin/cmake.exe" -S $src -B $bin -G Ninja "-DCMAKE_C_COMPILER=$MingwBin/gcc.exe" "-DCMAKE_MAKE_PROGRAM=$MingwBin/ninja.exe" '-DCMAKE_POLICY_VERSION_MINIMUM=3.5' -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DUNITTEST=OFF -DLPCNET=OFF '-DCMAKE_SHARED_LINKER_FLAGS=-static-libgcc'
if ($LASTEXITCODE) { throw 'Codec2 configure failed' }
& "$MingwBin/cmake.exe" --build $bin --target codec2 --parallel 8
if ($LASTEXITCODE) { throw 'Codec2 build failed' }
