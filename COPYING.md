# SDRX licensing and source

Copyright © 2026 SDRX contributors.

SDRX original code is free software. You can redistribute it and modify it under
the GNU General Public License as published by the Free Software Foundation,
either version 3 of the License or, at your option, any later version
(SPDX identifier `GPL-3.0-or-later`).

SDRX is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY, without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the [GNU General Public License](LICENSE) for details.

## Source for this build

[SDRX 2.0.0 source and build scripts](https://github.com/huskyyy177/SDRX/tree/v2.0.0)
are available alongside the [Windows release](https://github.com/huskyyy177/SDRX/releases/tag/v2.0.0).
See [Build and test](README.md#build-and-test) for the host, [component notes](CODECS.md)
for optional adapters, and the build manifest in the source tree for library versions.

Each third-party library, external helper, reference code, dataset, artwork and
test recording retains its own license. The project license grants no rights
to third-party trademarks. See the notices in licenses, third_party and the
individual receiver directories. The portable distribution includes the
relevant runtime notices. Qt is dynamically linked. Replaceable libraries
can be rebuilt and replaced in the application directory.

## Third-party source materials

Download [SDRX-2.0.0-third-party-sources.zip](https://github.com/huskyyy177/SDRX/releases/download/v2.0.0/SDRX-2.0.0-third-party-sources.zip) from the same release as the Windows ZIP. The archive includes source distributions, component notices, the SoapyRTLSDR modification, the adapters' build scripts and the vcpkg port recipes used for this release. The separately downloadable [SDRX source tree](https://github.com/huskyyy177/SDRX/archive/refs/tags/v2.0.0.zip) contains the complete host and its own tools. Keep these materials and the original notices available when redistributing the build.

- The host uses the single-precision threaded FFTW 3.3.11 port. The DAB helper uses a separate FFTW 3.3.10 build. See `licenses/fftw3` and `licenses/dab` in the runtime.
- The Qt 6.8.3 libraries and FFmpeg 7.1 are dynamically loaded or linked. Their source archives and license texts accompany this build. Users may replace the shared libraries with compatible modified builds and debug those modifications. Use the same Qt ABI and compiler architecture, and replace a module's plugins and QML imports together with its DLLs.
- The Windows RTL module is built from SoapyRTLSDR 0.3.4 with the changes in `cmake/soapy-rtl/gain.patch`. Set `SOAPY_RTL_SOURCE` to the extracted unmodified source directory. The CMake project under `cmake/soapy-rtl` applies the patch to a private build directory. It uses Git, SoapySDR 0.8.1 development files and librtlsdr 2.0.2. For example, from the SDRX repository in a developer shell with the required packages on `CMAKE_PREFIX_PATH` run the following commands.

```powershell
cmake -S cmake/soapy-rtl -B rtl-build -A x64 -DSOAPY_RTL_SOURCE=C:/src/SoapyRTLSDR
cmake --build rtl-build --config Release
```

Place `rtlsdrSupport.dll` in `lib/SoapySDR/modules0.8` and its compatible `rtlsdr.dll` and `libusb-1.0.dll` next to `sdrx.exe`. The module reports only the discrete levels supplied by the device library.

- The four standalone receiver helpers retain separate runtime directories. See their local source pointers, license texts and `licenses/helper-libraries`. The Cygwin and MinGW source materials include runtime libraries used by these helpers. GCC runtime libraries are subject to the applicable GCC Runtime Library Exception. Microsoft runtime files and Windows system components remain subject to their vendor's terms.
- The source materials for Rust-based adapters include the upstream DSP projects and crate sources. Use the versions and patches in the corresponding `tools/build_*.py` scripts. DecDRM uses a modified FDK AAC library as described in `licenses/drm/NOTICE.txt`. No patent license is granted by SDRX. Check applicable codec restrictions in your jurisdiction.
