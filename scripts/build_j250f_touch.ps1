param([string]$Output = "Build/J250fTouch", [switch]$PhysicalKeys)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$source = Join-Path $root 'Platforms/Samsung/J250fPkg/WindowsTouch'
$protocol = Join-Path $root 'Platforms/Samsung/J250fPkg/J250fEmmcDxe/Include'
$driver = 'ist3038h_touch'
if ($PhysicalKeys) { $driver = 'SamsungPhysicalKeys' }
$clang = (Get-Command clang -CommandType Application).Source
$bin = Split-Path -Parent $clang
$llvm = Split-Path -Parent $bin
$ddk = Join-Path $llvm 'include/ddk'
$kernel = Join-Path $llvm 'armv7-w64-mingw32/lib/libntoskrnl.a'
$null = New-Item -ItemType Directory -Force $Output
$target = (Resolve-Path $Output).Path
$headers = Join-Path $target 'arm32-headers'
$null = New-Item -ItemType Directory -Force $headers

# The Windows RT ARM32 stack location uses 8-byte packing.
$wdm = Get-Content -Raw (Join-Path $ddk 'wdm.h')
$wdm = $wdm -replace '(?m)^#include <pshpack4\.h>(?=\r?\n#endif\r?\ntypedef struct _IO_STACK_LOCATION)', '#include <pshpack8.h>'
[IO.File]::WriteAllText((Join-Path $headers 'wdm.h'), $wdm)

& (Join-Path $bin 'llvm-dlltool.exe') -m arm -d "$source/hidclass.def" -l "$target/hidclass.lib"
if ($LASTEXITCODE) { throw 'Could not build the HIDCLASS import library' }
& (Join-Path $bin 'llvm-dlltool.exe') -m arm -d "$source/hal.def" -l "$target/hal.lib"
if ($LASTEXITCODE) { throw 'Could not build the HAL import library' }

$flags = @(
    '--target=armv7-w64-windows-gnu', '-std=c11', '-ffreestanding', '-fno-builtin',
    '-fno-stack-protector', '-O2', '-Wall', '-Wextra', '-Werror',
    '-D_WIN32_WINNT=0x0603', '-DNTDDI_VERSION=0x06030000', '-D_ARM_',
    '-isystem', $headers, '-isystem', $ddk, '-I', $source, '-I', $protocol
)
& $clang @flags -c "$source/$driver.c" -o "$target/$driver.obj"
if ($LASTEXITCODE) { throw 'HID driver compilation failed' }

$link = @(
    '-flavor', 'link', '/machine:arm', '/driver', '/subsystem:native,6.03',
    '/entry:DriverEntry', '/nodefaultlib', "/out:$target/$driver.sys",
    "$target/$driver.obj", "$target/hidclass.lib", "$target/hal.lib", $kernel
)
& (Join-Path $bin 'ld.lld.exe') @link
if ($LASTEXITCODE) { throw 'HID driver linking failed' }
Copy-Item "$source/$driver.inf" "$target/$driver.inf"
Write-Output "$target/$driver.sys"
