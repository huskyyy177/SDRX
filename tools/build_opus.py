"""Build the pinned x64 Opus runtime used by the Angel61 audio channel."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import tarfile
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parents[1]
VERSION = "1.5.2"
DIGEST = "9480e329e989f70d69886ded470c7f8cfe6c0667cc4196d4837ac9e668fb7404"
URL = f"https://codeload.github.com/xiph/opus/tar.gz/refs/tags/v{VERSION}"


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("--build", type=Path, default=ROOT / "build")
    args.add_argument("--archive-cache", type=Path)
    options = args.parse_args()
    build = options.build.resolve()
    cache = (options.archive_cache or build / "codec-archives").resolve()
    cache.mkdir(parents=True, exist_ok=True)
    archive = cache / f"opus-v{VERSION}.tgz"
    if not archive.is_file():
        partial = archive.with_suffix(".part")
        with urlopen(URL, timeout=60) as response, partial.open("wb") as output:
            shutil.copyfileobj(response, output)
        if hashlib.sha256(partial.read_bytes()).hexdigest() != DIGEST:
            raise ValueError("Opus download failed SHA-256 verification")
        partial.replace(archive)
    with archive.open("rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != DIGEST:
            raise ValueError(f"Unexpected archive digest for {archive}")
    sources = build / "opus-source"
    with tarfile.open(archive) as package:
        package.extractall(sources, filter="data")
    # A source archive has no Git metadata. Report the version of the tag
    # through opus_get_version_string() just as a distribution build does.
    with (sources / f"opus-{VERSION}" / "CMakeLists.txt").open("a",encoding="utf8") as cmake:
        cmake.write(f'\ntarget_compile_definitions(opus PRIVATE PACKAGE_VERSION="{VERSION}")\n')
    output = build / "angel-audio"
    subprocess.run(["cmake", "-S", sources / f"opus-{VERSION}", "-B", output,
                    "-G", "Visual Studio 17 2022", "-A", "x64", "-DOPUS_BUILD_SHARED_LIBRARY=ON",
                    "-DOPUS_BUILD_TESTING=OFF", "-DOPUS_BUILD_PROGRAMS=OFF"], check=True)
    subprocess.run(["cmake", "--build", output, "--config", "Release", "--target", "opus", "--parallel"], check=True)
    print(output / "Release/opus.dll")


if __name__ == "__main__":
    main()
