# Third-party notices

Planck is Apache-2.0 (see `LICENSE`). These parts of the repository come from
other projects and keep their own licenses. Go module dependencies are
fetched by the Go toolchain and carry their licenses with them.

| Path | Origin | License |
|---|---|---|
| `drivers/audio/windows/` | [VirtualDrivers/Virtual-Audio-Driver](https://github.com/VirtualDrivers/Virtual-Audio-Driver) at `bb34fba15faf`, by MikeTheTech | MIT |
| `drivers/audio/windows/` (files marked "Copyright (c) Microsoft Corporation") | [Microsoft Windows Driver Samples](https://github.com/microsoft/Windows-driver-samples), SysVAD simple audio sample | Microsoft Public License (MS-PL) |
| `third_party/mygo/` | [egoist/mygo](https://github.com/egoist/mygo) | MIT |
| `blood/cmd/planck_gui/hotkey_portal_linux.c`, `blood/cmd/planck_gui/hotkeys_linux.h` (ported from MyGo) | [egoist/mygo](https://github.com/egoist/mygo) | MIT |
| `blood/` (Blood stdlib/packages & patterns adapted from Blood) | [anomalyco/blood](https://github.com/anomalyco/blood) at `v0.0.22` | MIT |
| `pkg/pyrowave/`, `blood/pkg/pyrowave/`, `blood/pkg/pyrowave_d3d11/` (codec and shaders ported from PyroWave) | [Themaister/pyrowave](https://github.com/Themaister/pyrowave) at `a32b05e0`, by Hans-Kristian Arntzen | MIT |
| `assets/fonts/Archivo*` | Archivo | SIL Open Font License 1.1 |
| `assets/fonts/MartianMono*` | Martian Mono | SIL Open Font License 1.1 |

The full license texts are in `drivers/audio/windows/LICENSE` (MIT and MS-PL),
`third_party/mygo/LICENSE`, `pkg/pyrowave/LICENSE.pyrowave`, and
`assets/fonts/OFL-*.txt`.

`drivers/audio/darwin/` (the macOS Planck Virtual Audio plug-in) is Planck's
own code under Apache-2.0 and contains no third-party code. Planck does not
bundle BlackHole or BackgroundMusic (GPL), or VB-CABLE (no redistribution
grant).

The Planck Virtual Audio driver is a separate kernel-mode program built from
`drivers/audio/windows/`; it is not linked into the Go binaries, which stay
Apache-2.0 and pure Go (`CGO_ENABLED=0`). MS-PL requires that source
distributions of the Microsoft-derived files keep the MS-PL text and their
notices, and that binary distributions be under a license that complies with
MS-PL.

The Linux and macOS programs of the Blood port contain these libraries. Their
bundles carry the licence texts in `licenses/` (`Contents/Resources/licenses`
in Planck.app), next to those of Blood, MyGo and the fonts:

| Library | Origin | License |
|---|---|---|
| OpenSSL 4.1.1 | [openssl/openssl](https://github.com/openssl/openssl) | Apache-2.0 |
| ngtcp2 1.26.0 | [ngtcp2/ngtcp2](https://github.com/ngtcp2/ngtcp2) | MIT |
| Opus 1.6.1 | [xiph/opus](https://github.com/xiph/opus) | BSD-3-Clause |
| wgpu-native 29.0.1.1 and its Rust crates (Linux) | [gfx-rs/wgpu-native](https://github.com/gfx-rs/wgpu-native) | MIT or Apache-2.0; `packaging/licenses/wgpu-native-29.0.1.1.txt` lists each crate |
| relative-pointer and pointer-constraints protocols (Linux) | [wayland-protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols) | MIT |

## Opus 1.5.2

Blood builds on Windows link [libopus](https://github.com/xiph/opus/tree/v1.5.2) statically. Distribute this notice with those binaries.

Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic,
                    Jean-Marc Valin, Timothy B. Terriberry,
                    CSIRO, Gregory Maxwell, Mark Borgerding,
                    Erik de Castro Lopo, Mozilla, Amazon

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of Internet Society, IETF or IETF Trust, nor the
names of specific contributors, may be used to endorse or promote
products derived from this software without specific prior written
permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER
OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

Opus is subject to the royalty-free patent licenses which are
specified at:

Xiph.Org Foundation:
https://datatracker.ietf.org/ipr/1524/

Microsoft Corporation:
https://datatracker.ietf.org/ipr/1914/

Broadcom Corporation:
https://datatracker.ietf.org/ipr/1526/
