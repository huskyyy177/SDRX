"""Build the optional DAB/DAB+ decoder for the Windows x64 host (Python 3.12+)."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
PACKAGES = {
    'fftw': ('https://fftw.org/fftw-3.3.10.tar.gz', '56c932549852cddcfafdab3820b0200c7742675be92179e59e6215b340e26467'),
    'faad': ('https://codeload.github.com/knik0/faad2/tar.gz/refs/tags/2.11.2', '3fcbd305e4abd34768c62050e18ca0986f7d9c5eca343fb98275418013065c0e'),
    'zlib': ('https://codeload.github.com/madler/zlib/tar.gz/refs/tags/v1.3.1', '17e88863f3600672ab49182f217281b6fc4d3c762bde361935e436a95214d05c'),
    'dab': ('https://codeload.github.com/JvanKatwijk/dab-cmdline/tar.gz/8b8230526a68d9ec52911dae0bd455cf1bb2fbad', '4a8e2ef4cd8caf80cceba80208f956c87eff6542d59c830bbaf93c9660929ac9'),
}


def source(name, cache, sources):
    url, digest = PACKAGES[name]
    archive = cache / (name + '.tar.gz')
    if not archive.exists():
        partial = archive.with_suffix('.part')
        with urllib.request.urlopen(url, timeout=90) as response, partial.open('wb') as output:
            shutil.copyfileobj(response, output)
        partial.replace(archive)
    with archive.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != digest:
            raise ValueError(f'Unexpected SHA-256: {archive}')
    with tarfile.open(archive) as tar:
        top = Path(tar.getmembers()[0].name).parts[0]
        tar.extractall(sources, filter='data')
    return sources / top


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mingw-bin', type=Path, default=None, help='directory containing gcc, g++, cmake and ninja')
    parser.add_argument('--build', type=Path, default=ROOT / 'build')
    parser.add_argument('--archive-cache', type=Path, help='directory for verified source archives')
    args = parser.parse_args()
    tools = args.mingw_bin or Path(shutil.which('gcc') or sys.exit('Supply --mingw-bin')).parent
    tools = tools.resolve()
    work = args.build.resolve() / 'dab-dependencies'
    prefix = work / 'install'
    cache = args.archive_cache or work / 'archives'
    cache.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ['PATH'])
    cmake = str(tools / 'cmake.exe')
    bridge = ROOT / 'cmake/dab-bridge'
    options = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5',
               f'-DCMAKE_INSTALL_PREFIX={prefix.as_posix()}', f'-DCMAKE_C_COMPILER={(tools/"gcc.exe").as_posix()}',
               f'-DCMAKE_CXX_COMPILER={(tools/"g++.exe").as_posix()}', f'-DCMAKE_MAKE_PROGRAM={(tools/"ninja.exe").as_posix()}']
    flags = {'fftw': ['-DENABLE_FLOAT=ON', '-DBUILD_TESTS=OFF'], 'faad': ['-DFAAD_BUILD_CLI=OFF'], 'zlib': ['-DZLIB_BUILD_EXAMPLES=OFF']}
    for name in PACKAGES:
        src = source(name, cache, work / 'src')
        builddir = work / name
        extra = ['-DBUILD_SHARED_LIBS=OFF', *flags.get(name, [])]
        if name == 'dab':
            subprocess.run([sys.executable, bridge / 'prepare.py', src], check=True)
            src = src / 'library'
            pthread = subprocess.check_output([tools / 'gcc.exe', '-print-file-name=libwinpthread.a'], env=env, text=True).strip()
            if not Path(pthread).is_file():
                raise FileNotFoundError('The x64 MinGW toolchain requires libwinpthread.a')
            extra = ['-DX64_DEFINED=ON', f'-DPTHREADS={Path(pthread).resolve().as_posix()}', '-DCMAKE_CXX_FLAGS=-DDAB_API_EXPORT -D_USE_MATH_DEFINES',
                     f'-DCMAKE_PREFIX_PATH={prefix.as_posix()}', f'-DZLIB_LIBRARY={(prefix/"lib/libzlibstatic.a").as_posix()}',
                     f'-DCMAKE_PROJECT_INCLUDE={(bridge/"attach.cmake").as_posix()}']
        subprocess.run([cmake, '-S', src, '-B', builddir, *options, *extra], env=env, check=True)
        subprocess.run([cmake, '--build', builddir, '--parallel', '6'], env=env, check=True)
        if name != 'dab':
            subprocess.run([cmake, '--install', builddir], env=env, check=True)
    output = args.build.resolve() / 'broadcast-dab/sdrx_dab.dll'
    output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(work / 'dab/sdrx_dab.dll', output)
    print(output)


if __name__ == '__main__':
    main()
