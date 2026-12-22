param([string]$Compiler='g++')
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$oldPath=$env:PATH
$compilerPath=(Get-Command $Compiler -ErrorAction Stop).Source
$env:PATH=(Split-Path -Parent $compilerPath)+';'+$env:PATH
Push-Location $root
try {
    New-Item -ItemType Directory build/host -Force | Out-Null
    $cc=Join-Path (Split-Path -Parent $compilerPath) 'gcc.exe'
    & $cc -O2 -DZSTD_DISABLE_ASM -c third_party/zstd/zstddeclib.c -o build/host/zstd.o
    if($LASTEXITCODE -ne 0){throw 'Decoder build failed'}
    & $Compiler -std=c++17 -O2 -municode -static -static-libgcc -static-libstdc++ -Wall -Wextra -Werror -Iinclude -Ithird_party/zstd src/input.cpp src/cache.cpp tests/cache_probe.cpp build/host/zstd.o -o build/host/cache-probe.exe
    if($LASTEXITCODE -ne 0){throw 'Cache probe build failed'}
    python tests/test_cache.py build/host/cache-probe.exe
    if($LASTEXITCODE -ne 0){throw 'Cache tests failed'}
    & $Compiler -std=c++17 -O2 -static -static-libgcc -static-libstdc++ -Wall -Wextra -Werror -Itests/mock -Iinclude src/input.cpp src/native_input.cpp tests/native_backend_probe.cpp -o build/host/native-backend.exe
    if($LASTEXITCODE -ne 0){throw 'Native backend probe build failed'}
    python tests/test_native_backend.py build/host/native-backend.exe
    if($LASTEXITCODE -ne 0){throw 'Native backend tests failed'}
    & $Compiler -std=c++17 -O2 -static -static-libgcc -static-libstdc++ -Wall -Wextra -Werror -Iinclude src/input.cpp src/update.cpp src/http.cpp src/profile.cpp src/layout.cpp tests/test_app_core.cpp -o build/host/app-core-test.exe
    if($LASTEXITCODE -ne 0){throw 'App core build failed'}
    & $Compiler -std=c++17 -O2 -static -static-libgcc -static-libstdc++ -Wall -Wextra -Werror -Iinclude tests/test_frame_acquire.cpp -o build/host/frame-acquire-test.exe
    if($LASTEXITCODE -ne 0){throw 'Frame acquisition test build failed'}
    & build/host/frame-acquire-test.exe
    if($LASTEXITCODE -ne 0){throw 'Frame acquisition tests failed'}
    & $Compiler -std=c++17 -O2 -pthread -static -static-libgcc -static-libstdc++ -Wall -Wextra -Werror -Iinclude tests/test_priority_lock.cpp -o build/host/priority-lock-test.exe
    if($LASTEXITCODE -ne 0){throw 'Priority-lock test build failed'}
    & build/host/priority-lock-test.exe
    if($LASTEXITCODE -ne 0){throw 'Priority-lock tests failed'}
    & $Compiler -std=c++17 -O2 -static -static-libgcc -static-libstdc++ -Wall -Wextra -Werror -Itests/tls_mock -Iinclude tests/test_tls_socket.cpp -o build/host/tls-socket-test.exe
    if($LASTEXITCODE -ne 0){throw 'TLS socket test build failed'}
    & build/host/tls-socket-test.exe
    if($LASTEXITCODE -ne 0){throw 'TLS socket tests failed'}
    $taskTemp=Join-Path $env:TEMP ('n-launcher-app-core-'+[guid]::NewGuid().ToString('N'))
    & build/host/app-core-test.exe $taskTemp
    if($LASTEXITCODE -ne 0){throw 'App core tests failed'}
    python tools/prepare_flow_sw1.py
    if($LASTEXITCODE -ne 0){throw 'Switch 1 runtime preparation failed'}
    & $cc -O2 -Wall -Wextra -Werror -DNL_COMPAT_NO_ZSTD_COMPRESS -Ithird_party/zstd -Ibuild/flow-sw1/menu/source -c build/flow-sw1/menu/source/compat_core.c -o build/host/compat_core.o
    if($LASTEXITCODE -ne 0){throw 'compat_core build failed'}
    & $Compiler -std=c++17 -O2 -static -static-libgcc -static-libstdc++ -Wall -Wextra -Werror -Iinclude -Ithird_party/zstd -Ibuild/flow-sw1/menu/source src/sw1_compat.cpp tests/test_sw1_compat.cpp build/host/compat_core.o build/host/zstd.o -o build/host/sw1-compat-test.exe
    if($LASTEXITCODE -ne 0){throw 'SW1 compat test build failed'}
    $compatTemp=Join-Path $env:TEMP ('n-launcher-sw1-compat-'+[guid]::NewGuid().ToString('N'))
    & build/host/sw1-compat-test.exe $compatTemp
    if($LASTEXITCODE -ne 0){throw 'SW1 compat tests failed'}

} finally {$env:PATH=$oldPath;Pop-Location}
