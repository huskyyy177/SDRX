"""Install the optional standalone receive codecs for the Windows workbench.

Archives are pinned, verified and each helper keeps its own DLL directory. The
fixed program arguments in StreamDecoder only connect standard input/output.
"""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import shutil
from urllib.request import urlopen
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
CODECS = {
    'pager': ('EliasOenal/multimon-ng', '1.6.1', 'multimon-ng-win64.zip',
              '115946771798e110c76b9dc40eedf285692c5ac0a37386509586d904d92244a0', 'multimon-ng.exe'),
    'vdl2': ('z1000biker/dumpvdl2', 'v2.7.0-windows-x64-r2', 'dumpvdl2-2.7.0-windows-x64-r2.zip',
             'b1fbb41902838a52c8239c242bf6bcd7d55ff113483fc18d45c01c105ed5a022', 'dumpvdl2.exe'),
    'hfdl': ('z1000biker/dumphfdl', 'v1.7.0-windows3-airspyhf-timestamp', 'dumphfdl-1.7.0-windows-x64-soapy-airspyhf-timestamp.zip',
             '796d0853c16047580a9b6d52384e935e59289f16d928f6c5d0d3b25b08cbec1d', 'dumphfdl.exe'),
    'p25': ('lwvmobile/dsd-fme', '20260715', 'dsd-fme-x86-64-cygwin-portable-20260715.zip',
            '006cfa420e79033b51ded97ed4d2d0a9715e350ffcfe35c41e89b9e6ef00e9f8', 'dsd-fme.exe'),
}


def install(kind, cache, output):
    repo, tag, name, digest, executable = CODECS[kind]
    archive = cache / name
    if not archive.exists():
        temp = archive.with_suffix('.part')
        with urlopen(f'https://github.com/{repo}/releases/download/{tag}/{name}', timeout=60) as response, temp.open('wb') as f:
            shutil.copyfileobj(response, f)
        temp.replace(archive)
    with archive.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != digest:
            raise ValueError(f'Unexpected archive hash for {name}')
    dest = output / kind
    dest.mkdir(parents=True, exist_ok=True)
    with ZipFile(archive) as z:
        exe = next(PurePosixPath(n) for n in z.namelist() if PurePosixPath(n).name == executable)
        for member in z.infolist():
            p = PurePosixPath(member.filename)
            if p.parent != exe.parent or member.is_dir():
                continue
            if not (p == exe or p.suffix.lower()=='.dll' or p.name == 'systable.conf' or p.name.lower().startswith(('license','copying'))):
                continue
            with z.open(member) as src, (dest / p.name).open('wb') as dst:
                shutil.copyfileobj(src, dst)
    (dest/'SOURCE.txt').write_text(f'{executable}\nhttps://github.com/{repo}/releases/tag/{tag}\nArchive SHA256: {digest}\n', encoding='utf8')
    if kind == 'vdl2':
        from build_vdl2 import rebuild
        rebuild(cache.resolve(), dest.resolve(), ROOT / 'build/receiver-vdl2')
        with (dest / 'SOURCE.txt').open('a', encoding='utf8') as f:
            f.write('SDRX uses sdrx_vdl2.exe rebuilt from dumpvdl2 v2.7.0 with binary I/Q file input. See tools/build_vdl2.py.\n')
    print(dest / executable)


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--archive-cache', type=Path, default=ROOT/'build/receiver-archives')
    ap.add_argument('--output',type=Path,default=ROOT/'build/receiver-codecs')
    ap.add_argument('codecs',nargs='*',help='pager, vdl2, hfdl, p25 (default: all)')
    args=ap.parse_args(); args.archive_cache.mkdir(parents=True, exist_ok=True)
    for kind in args.codecs or CODECS:
        if kind not in CODECS: ap.error(f'Unknown codec {kind}')
        install(kind,args.archive_cache,args.output)
