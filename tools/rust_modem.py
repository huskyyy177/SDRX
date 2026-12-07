import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import urllib.request

def build_modem(root, description, project, archive_name, repo, rev, sha, crate, bridge, dependencies):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument('--build', type=Path, default=root/'build')
    parser.add_argument('--archive-cache', type=Path)
    parser.add_argument('--offline', action='store_true')
    args = parser.parse_args()
    build = args.build.resolve()
    work = build/f'{project}-dependencies'
    cache = args.archive_cache or work/'archives'
    cache.mkdir(parents=True, exist_ok=True)
    archive = cache/(archive_name+'.tar.gz')
    if not archive.exists():
        part = archive.with_suffix('.part')
        urllib.request.urlretrieve(f'https://codeload.github.com/{repo}/tar.gz/{rev}', part)
        part.replace(archive)
    with archive.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != sha:
            raise ValueError(f'Unexpected {repo} source hash')
    with tarfile.open(archive) as t:
        t.extractall(work, filter='data')
    src = work/f'{repo.split("/")[-1]}-{rev}'
    shutil.copytree(root/'cmake'/bridge, src/'crates'/crate, dirs_exist_ok=True)
    with (src/'Cargo.lock').open('a', encoding='utf8') as lock:
        lock.write(f'\n[[package]]\nname = "{crate}"\nversion = "0.5.0"\ndependencies = [\n')
        for dep in sorted(dependencies):
            lock.write(f' "{dep}",\n')
        lock.write(']\n')
    env = dict(os.environ, CARGO_TARGET_DIR=str(build/f'{project}-target'))
    cmd = ['cargo','build','--locked','--release','-p',crate]
    if args.offline:
        cmd.append('--offline')
    subprocess.run(cmd, cwd=src, env=env, check=True)
    print(Path(env['CARGO_TARGET_DIR']) / 'release' / (crate.replace('-', '_')+'.dll'))
