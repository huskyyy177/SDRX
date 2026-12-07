"""Rebuild the optional Windows DRM30 in-process receiver/transmitter (Python 3.12+, Rust MSVC, CMake)."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
SOURCES = {
    'drm-core': ('CasualArclamp/DecDRM', '7ab4895f4c757bb70038442fce96e737a7963111', '5cb179341ee8e40ea9cf293c8077d89d15e5d7a88a57cda02f9fd6d72a3b07f1'),
    'fdk-aac': ('mstorsjo/fdk-aac', 'refs/tags/v2.0.3', 'e25671cd96b10bad896aa42ab91a695a9e573395262baed4e4a2ff178d6a3a78'),
    'libxaac': ('ittiam-systems/libxaac', 'refs/tags/v0.1.13', '606ac21d806b120c588e669464bb7f2157d5a638f60f54d3b9ab9b9d2eecd309'),
    'opus': ('xiph/opus', 'refs/tags/v1.6.1', 'bf0b97ec7a65890b8db90ef94c4d6c18de12584c3085031953a10986f5917745'),
}


def extract(name, directory, cache):
    repo, rev, digest = SOURCES[name]
    archive = cache / (name + '.tar.gz')
    if not archive.is_file():
        partial = archive.with_suffix('.part')
        urllib.request.urlretrieve(f'https://codeload.github.com/{repo}/tar.gz/{rev}', partial)
        partial.replace(archive)
    with archive.open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != digest:
            raise ValueError(f'Unexpected archive hash: {archive}')
    with tarfile.open(archive) as tar:
        for member in tar:
            parts = Path(member.name).parts[1:]
            if parts:
                member.name = '/'.join(parts)
                tar.extract(member, directory, filter='data')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT/'build')
    parser.add_argument('--archive-cache', type=Path)
    parser.add_argument('--offline', action='store_true', help='use local Cargo registry cache')
    args = parser.parse_args()
    work = args.build.resolve() / 'drm-dependencies'
    cache = args.archive_cache or work / 'archives'
    cache.mkdir(parents=True, exist_ok=True)
    source = work/'src'
    for name in SOURCES:
        extract(name, source if name=='drm-core' else source/'third_party'/name, cache)
    # The embedded station sends its existing transmit_frame() output directly to SDRX.
    plan = source/'crates/decdrm-station/src/plan.rs'
    text = plan.read_text('utf8')
    check = '    if out.file.is_none() && out.device.is_none() {\n        p.push("output: set `file` and/or `device`");\n    }'
    if text.count(check) != 1:
        raise ValueError('Unrecognized station validation code')
    plan.write_text(text.replace(check, '    // The SDRX host consumes transmit_frame() directly.'), 'utf8')
    crate = source/'crates/sdrx-drm'
    shutil.copytree(ROOT/'cmake/drm-bridge', crate, dirs_exist_ok=True)
    lock = source/'Cargo.lock'
    # Cargo builds use the pinned upstream dependency graph plus the single host crate.
    lock.write_text(lock.read_text('utf8') + '\n[[package]]\nname = "sdrx-drm"\nversion = "0.5.0"\ndependencies = [\n "decdrm-engine",\n "decdrm-station",\n]\n', 'utf8')
    env = dict(os.environ, CARGO_TARGET_DIR=str(args.build.resolve()/'drm-target'))
    cmd = ['cargo','build','--release','--locked','-p','sdrx-drm']
    if args.offline:
        cmd.append('--offline')
    subprocess.run(cmd,cwd=source,env=env,check=True)
    print(Path(env['CARGO_TARGET_DIR'])/'release/sdrx_drm.dll')


if __name__ == '__main__':
    main()
