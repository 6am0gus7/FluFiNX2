#!/bin/sh
# Linux/WSL counterpart of build-switch2.ps1 (with build-probe.ps1): builds and verifies the diagnostics probe, the
# generic runtime and the FluFiNX2 NRO with a devkitPro + ounce-devkit installation (devkitA64, switch-tools,
# libounce, ouncevk, libkaihen). Releases still come from the pinned Windows SDK in CI.
#   scripts/build-switch2.sh [devkitpro-root] [python]
# Without a local devkit, ounce-devkit's Docker image (docker build -t ounce-devkit . in its repository) works too:
#   docker run --rm -v "$PWD:/src" -w /src ounce-devkit sh -c 'apt-get update && apt-get install -y python3-venv &&
#     python3 -m venv /tmp/v && /tmp/v/bin/pip install -r requirements-build.txt && scripts/build-switch2.sh /opt/devkitpro /tmp/v/bin/python'
set -eu
SDK=${1:-${DEVKITPRO:-/opt/devkitpro}}
PY=${2:-python3}
cd "$(dirname "$0")/.."
export DEVKITPRO="$SDK" PATH="$SDK/devkitA64/bin:$SDK/tools/bin:$PATH"
"$PY" -c "import PIL" || { echo "Install build requirements: $PY -m pip install -r requirements-build.txt" >&2; exit 1; }
arch="-mcpu=cortex-a78c+crypto -mtp=soft"
mkdir -p build/switch2 build/generated dist
version=$(cut -s -d'"' -f2 include/nx2link/version.hpp | head -n 1)

# diagnostics probe (build-probe.ps1)
aarch64-none-elf-gcc -c -mcpu=cortex-a78c+crypto fixtures/module.S -o build/switch2/fixture.o
aarch64-none-elf-objcopy -O binary --only-section=.text build/switch2/fixture.o build/switch2/fixture.bin
"$PY" tools/embed_fixture.py build/switch2/fixture.bin build/generated/fixture.hpp
aarch64-none-elf-gcc -c -O2 -fPIE $arch -ffunction-sections -fdata-sections -DZSTD_DISABLE_ASM third_party/zstd/zstddeclib.c -o build/switch2/zstd.o
"$PY" tools/prepare_zbic.py
aarch64-none-elf-gcc -O2 -fPIE $arch -ffunction-sections -fdata-sections -DNX2_LOADER -c build/generated/zbic.c -o build/switch2/zbic.o
aarch64-none-elf-g++ -std=c++17 -O2 -fPIE -Wall -Wextra -Werror $arch -ftls-model=local-exec -D__SWITCH__ -D__SWITCH2__ \
    -ffunction-sections -fdata-sections "-specs=$SDK/libounce/switch.specs" -Iinclude -Ibuild/generated -Ithird_party/zstd \
    -isystem "$SDK/libounce/include" -Wl,--gc-sections -Wl,-Map,build/switch2/nx2-link-switch2.map \
    src/input.cpp src/program.cpp src/loader_probe.cpp src/switch_main.cpp build/switch2/zstd.o build/switch2/zbic.o \
    "-L$SDK/libounce/lib" "-L$SDK/portlibs/switch2/lib" -lkaihen -lnx -o build/switch2/nx2-link-switch2.elf
nacptool --create 'FluFiNX2 - Diagnostics' '6am0gus7 / David Kalil Braga' "$version" build/switch2/app.nacp
elf2nro build/switch2/nx2-link-switch2.elf dist/loader-probe.nro --nacp=build/switch2/app.nacp "--icon=$SDK/libounce/default_icon.jpg"
"$PY" tools/verify_switch2_package.py dist/loader-probe.nro build/switch2/nx2-link-switch2.map
(cd dist && sha256sum loader-probe.nro > probe-SHA256SUMS.txt)

# generic runtimes (Switch 2 NUP + Switch 1 Direct) and the application (build-switch2.ps1)
"$PY" tools/build_runtime.py --sdk "$SDK"
"$PY" tools/build_runtime_sw1.py --sdk "$SDK"
"$PY" tools/build_gui.py --compiler "$SDK/devkitA64/bin/aarch64-none-elf-g++" --sdk "$SDK"
(cd dist && sha256sum flufinx2.nro > SHA256SUMS.txt && cat SHA256SUMS.txt)
