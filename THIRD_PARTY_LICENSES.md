# Third-Party Licenses

This file retains copyright notices and license texts for third-party code and research integrated into ZVE10-Plugin.

## Dmitry Vyukov's bounded queue

The sequence-numbered queue in `src/zvp_mode_dial_driver.c` follows this design.

- [Bounded MPMC queue](https://sites.google.com/site/1024cores/home/lock-free-algorithms/queues/bounded-mpmc-queue)
- [Simplified BSD license](https://sites.google.com/site/1024cores/home/code-license)

```text
Copyright (c) 2010-2011 Dmitry Vyukov. All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY DMITRY VYUKOV "AS IS" AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL DMITRY VYUKOV OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT,
INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.

The views and conclusions contained in the software and documentation
are those of the authors and should not be interpreted as representing
official policies, either expressed or implied, of Dmitry Vyukov.
```

---

## `ivica00/bionz-x-research` (MTF2 Native Touch, HdComp0 / Cine422 / BitrateBoost & OpenGate32)

Applies to `bionz-x-research`-derived portions (`MTF2`, `mods/hd_comp0/hd_comp0.c`, `mods/cine422/cine422.c`, `mods/bitrate_boost/bitrate_boost.c`, and `mods/open_gate/open_gate.c`) in:
- `include/zvp_menu_touch.h`
- `src/zvp_menu_touch.c`
- `src/zvp_mtf_trampoline.S`
- `include/zvp_hires.h`
- `src/zvp_hires.c`
- `include/zvp_opengate.h`
- `src/zvp_opengate.c`

Upstream repository: https://github.com/ivica00/bionz-x-research

```text
MIT License

Copyright (c) 2026 ivica00

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

---

## ChaN TJpgDec (LVGL submodule: `third_party/lvgl/src/libs/tjpgd/`)

Used by the Double Exposure module for integer-only Baseline JPEG decoding. The build
copies `tjpgd.c` unchanged into the build directory and generates a `tjpgdcnf.h` with
`JD_USE_SCALE 1` so that native 1/1, 1/2, 1/4 and 1/8 output scaling is available;
the LVGL submodule source tree itself is never modified.

```text
TJpgDec - Tiny JPEG Decompressor R0.03                      (C)ChaN, 2021

Copyright (C) 2021, ChaN, all right reserved.

The TJpgDec is a free software and there is NO WARRANTY.
No restriction on use. You can use, modify and redistribute it for
personal, non-profit or commercial products UNDER YOUR RESPONSIBILITY.
Redistributions of source code must retain the above copyright notice.
```

---


## LodePNG (LVGL submodule: `third_party/lvgl/src/libs/lodepng/`)

Used by the Pose Guide module (`src/zvp_pose.c`) to decode loose `.PNG` pose line-art
files placed in SD card `/ZVP/POSES/`. The build generates a decoder-only configuration
copy in the build directory without modifying the LVGL submodule.

```text
LodePNG version 20230410

Copyright (c) 2005-2023 Lode Vandevenne

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

    1. The origin of this software must not be misrepresented; you must not
    claim that you wrote the original software. If you use this software
    in a product, an acknowledgment in the product documentation would be
    appreciated but is not required.

    2. Altered source versions must be plainly marked as such, and must not be
    misrepresented as being the original software.

    3. This notice may not be removed or altered from any source
    distribution.
```

---

## `dino2048/ZV-E10-Custom-LUT` (GPLv3)

The initial LUT / filter version of ZVE10-Plugin was ported from `dino2048/ZV-E10-Custom-LUT`. The filter module was subsequently reworked and reimplemented in ZVE10-Plugin. Special thanks to `dino2048` for the foundational Custom LUT work and open-source release.

- Upstream repository: https://github.com/dino2048/ZV-E10-Custom-LUT
- License: GNU General Public License v3.0 (GPLv3) — https://www.gnu.org/licenses/gpl-3.0.html

---

## `shenmintao/V-Log-Alchemy` (Apache License 2.0)

11 curated film and camera look profiles (`leica-classic`, `leica-natural`, `red-ipp2-soft`, `red-filmbias`, `red-bleach`, `red-offset`, `red-achromic`, `cineon-2383`, `cineon-3513`, `fuji-acros`, and `nikon-nlog709`) in:
- `assets/lut/zvp_default.zplook` / `include/zvp_zplook_builtins.h` (slots 60–70; merged into V3, no standalone pack)

were converted and fitted into ZV-E10 hardware parameter sets from source `.cube` LUTs in `shenmintao/V-Log-Alchemy`.

- Upstream repository: https://github.com/shenmintao/V-Log-Alchemy
- License: Apache License, Version 2.0 (see `build-looks/vlog_alchemy/LICENSE` or https://www.apache.org/licenses/LICENSE-2.0)

