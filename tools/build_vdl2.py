"""Rebuild the VDL2 file receiver with binary input on Windows (x64 MinGW)."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parents[1]
GLIB = "mingw-w64-ucrt-x86_64-glib2-2.84.0-1-any.pkg.tar.zst"
SOURCES = {
    "dumpvdl2-2.7.0.tar.gz": ("https://codeload.github.com/szpajder/dumpvdl2/tar.gz/refs/tags/v2.7.0", "89f59e45e64e9fc3d2db4aba57ad4fff3ef17ff0a60a6371d1746efd01713e0f"),
    "libacars-2.2.1.tar.gz": ("https://codeload.github.com/szpajder/libacars/tar.gz/refs/tags/v2.2.1", "94b1669ce73f085494fb768a02aab8ac0f4e52704759269b9c526637aa6db7d9"),
    GLIB: ("https://repo.msys2.org/mingw/ucrt64/"+GLIB, "3f5b40bc027c16693922e13164af2773dfe27e3b9c4371b6ae8cbe7729dc578d"),
    "patch_dumpvdl2_windows.py": ("https://raw.githubusercontent.com/z1000biker/dumpvdl2/beef3053bae080ca439f179a3d4124bd7fdd9faa/ci/patch_dumpvdl2_windows.py", "d6ef54d88a139c1508ab9a04f0fd6c3721e7baa0b72b7cdd2f9b9a628a621a02"),
}


def rebuild(cache, destination, work):
    tools = Path(shutil.which("gcc") or sys.exit("Install an x64 MinGW GCC toolchain and Ninja")).parent
    cache.mkdir(parents=True, exist_ok=True)
    work.mkdir(parents=True, exist_ok=True)
    for name,(url,digest) in SOURCES.items():
        path = cache / name
        if not path.is_file():
            with urlopen(url, timeout=60) as response, path.open("wb") as output:
                shutil.copyfileobj(response, output)
        with path.open("rb") as f:
            if hashlib.file_digest(f,"sha256").hexdigest()!=digest:
                raise ValueError(f"Unexpected digest for {name}")
        if name.endswith(".py"): continue
        with tarfile.open(path) as archive:
            members = None
            if name==GLIB:
                members = [m for m in archive if m.isfile() and (m.name.startswith(("ucrt64/include/glib-2.0/","ucrt64/lib/glib-2.0/")) or m.name.endswith("libglib-2.0.dll.a"))]
            archive.extractall(work, members=members, filter="data")
    source = work / "dumpvdl2-2.7.0"
    subprocess.run([sys.executable,cache/"patch_dumpvdl2_windows.py"], cwd=source, check=True)
    main = source/"src/dumpvdl2.c"
    text = main.read_text(encoding="utf-8")
    if text.count('fopen(path, "r")')!=1: raise ValueError("Unexpected VDL2 file reader")
    main.write_text(text.replace('fopen(path, "r")','fopen(path, "rb")'), encoding="utf-8")
    # Link the receiver to the same libacars and GLib ABI as the portable package.
    # Only the headers and import libraries are needed for this build.
    prefix = work/"ucrt64"
    acars = work/"libacars-2.2.1"
    pkg = work/"pkgconfig"
    pkg.mkdir(exist_ok=True)
    def pc(name,version,libs,includes):
        (pkg/(name+".pc")).write_text(f"Name: {name}\nDescription: VDL2 private build dependency\nVersion: {version}\nLibs: -L\"{(prefix/'lib').as_posix()}\" -l{libs}\nCflags: {includes}\n",encoding="utf-8")
    pc("glib-2.0","2.84.0","glib-2.0",f'-I"{prefix.as_posix()}/include/glib-2.0" -I"{prefix.as_posix()}/lib/glib-2.0/include"')
    pc("libacars-2","2.2.1","acars-2",f'-I"{acars.as_posix()}"')
    lib = destination/"libacars-2.dll"
    subprocess.run([tools/"gendef.exe",str(lib)],cwd=work,check=True)
    subprocess.run([tools/"dlltool.exe","-d",work/"libacars-2.def","-D",lib.name,"-l",prefix/"lib/libacars-2.dll.a"],check=True)
    env=dict(os.environ, PKG_CONFIG_LIBDIR=str(pkg),PKG_CONFIG_PATH=str(pkg))
    build=work/"obj"
    args=["cmake","-S",source,"-B",build,"-G","Ninja","-DCMAKE_BUILD_TYPE=Release","-DCMAKE_POLICY_VERSION_MINIMUM=3.5",f"-DCMAKE_C_COMPILER={tools.as_posix()}/gcc.exe",f"-DPKG_CONFIG_EXECUTABLE={tools.as_posix()}/pkgconf.exe"]
    for var,library in [("LIBM","libm.a"),("LIBPTHREAD","libpthread.a")]:
        full=Path(subprocess.check_output([tools/"gcc.exe",f"-print-file-name={library}"],text=True).strip()).resolve()
        args.append(f"-D{var}={full.as_posix()}")
    args += [f"-D{feature}=OFF" for feature in ("RTLSDR","MIRISDR","SDRPLAY","SDRPLAY3","SOAPYSDR","ETSY_STATSD","SQLITE","ZMQ","RAW_BINARY_FORMAT")]
    subprocess.run(args,env=env,check=True)
    subprocess.run(["cmake","--build",build,"--parallel","12"],env=env,check=True)
    shutil.copy2(build/"src/dumpvdl2.exe", destination/"sdrx_vdl2.exe")
    print(destination/"sdrx_vdl2.exe")


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive-cache",type=Path,default=ROOT/"build/receiver-archives")
    parser.add_argument("--output",type=Path,default=ROOT/"build/receiver-codecs/vdl2")
    args=parser.parse_args()
    rebuild(args.archive_cache.resolve(), args.output.resolve(), ROOT/"build/receiver-vdl2")
