# Builds dist\BloodDesk.exe. Needs Blood, Clang 16+, lld-link, the MSVC C++ Build Tools and a Windows SDK.
# With -Release it also makes the files of a release, and needs Inno Setup 6 for the one that installs it.
param([switch]$Release)
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

New-Item -ItemType Directory -Force dist | Out-Null
$exe = Join-Path (Get-Location).Path 'dist\BloodDesk.exe'

# Not every computer has Microsoft's compiler runtime, so it goes into the program. Blood always links to
# the one in VCRUNTIME140.dll. A folder in front of the others has the static one under the same names. The
# C library stays the one of Windows, also for the static runtime.
$before = $env:LIB
if (-not $env:LIB) {
    $newest = { param($in) Get-ChildItem $in -Directory | Where-Object Name -Match '^\d+(\.\d+)+$' | Sort-Object { [version]$_.Name } | Select-Object -Last 1 -ExpandProperty FullName }
    $studio = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $studio) { throw 'the MSVC C++ Build Tools are missing' }
    $sdk = & $newest (Join-Path (Get-ItemProperty 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Microsoft SDKs\Windows\v10.0').InstallationFolder 'Lib')
    $env:LIB = "$(& $newest "$studio\VC\Tools\MSVC")\lib\x64;$sdk\ucrt\x64;$sdk\um\x64"
}
$static = Join-Path (Get-Location).Path 'build\runtime'
New-Item -ItemType Directory -Force $static | Out-Null
$stands = [ordered]@{ 'vcruntime.lib' = 'libvcruntime.lib'; 'msvcrt.lib' = 'libcmt.lib'; 'libucrt.lib' = 'ucrt.lib' }
foreach ($name in $stands.Keys) {
    $from = $env:LIB -split ';' | Where-Object { $_ -and $_ -ne $static } | ForEach-Object { Join-Path $_ $stands[$name] } | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $from) { throw "cannot find $($stands[$name]) of the MSVC C++ Build Tools and the Windows SDK" }
    Copy-Item $from (Join-Path $static $name)
}
$env:LIB = "$static;$env:LIB"
blood build -o $exe
$failed = $LASTEXITCODE
$env:LIB = $before
if ($failed) { throw "blood build failed ($failed)" }
$bytes = [IO.File]::ReadAllBytes($exe)
if ([Text.Encoding]::ASCII.GetString($bytes) -match '(VCRUNTIME|MSVCP)\d+[_0-9A-Z]*\.dll') {
    throw "$exe needs $($Matches[0]), which not every computer has"
}

# Has Windows look for the DLLs that the program names only among its own. Otherwise one that lies next to it,
# such as in Downloads, would run with its rights. Blood does not let a package pass /DEPENDENTLOADFLAG to the
# linker, so this writes what that would: LOAD_LIBRARY_SEARCH_SYSTEM32, 78 bytes into the load configuration.
$pe = [BitConverter]::ToInt32($bytes, 60)
$config = [BitConverter]::ToUInt32($bytes, $pe + 216)
$at = 0
for ($i = 0; $i -lt [BitConverter]::ToUInt16($bytes, $pe + 6); $i++) {
    $section = $pe + 24 + [BitConverter]::ToUInt16($bytes, $pe + 20) + 40 * $i
    $into = [long]$config - [BitConverter]::ToUInt32($bytes, $section + 12)
    if ($into -ge 0 -and $into -lt [BitConverter]::ToUInt32($bytes, $section + 16)) { $at = [BitConverter]::ToUInt32($bytes, $section + 20) + $into }
}
if (-not $config -or -not $at -or [BitConverter]::ToUInt32($bytes, $at) -lt 80) { throw "$exe has no load configuration" }
[BitConverter]::GetBytes([uint16]0x800).CopyTo($bytes, $at + 78)
[IO.File]::WriteAllBytes($exe, $bytes)

# The driver of the virtual monitor. It uses no C library, so that it runs on any Windows as it is.
New-Item -ItemType Directory -Force build | Out-Null
$driver = Join-Path (Get-Location).Path 'build\blooddesk-monitor.dll'
$clang = if ($env:BLOOD_CC) { $env:BLOOD_CC } else { 'clang' }
& $clang --target=x86_64-pc-windows-msvc -std=c23 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0A00 `
    -shared -nostdlib -fuse-ld=lld '-Wl,/entry:DllMain' -o $driver native/win/monitor/monitor.c -lkernel32 -ld3d11 -ldxgi -lavrt -ldxguid -luuid
if ($LASTEXITCODE) { throw "building the virtual monitor failed ($LASTEXITCODE)" }
$parts = @{ MONITOR_DLL = [IO.File]::ReadAllBytes($driver); MONITOR_INF = [IO.File]::ReadAllBytes((Join-Path (Get-Location).Path 'native/win/monitor/monitor.inf')) }

# Blood has no setting for a program's icon, so put it in afterwards. A program stores each picture
# on its own, plus a list that names them by number instead of by position in the file.
$ico = [IO.File]::ReadAllBytes((Join-Path (Get-Location).Path 'assets/icon.ico'))
$count = [BitConverter]::ToUInt16($ico, 4)
$list = New-Object byte[] (6 + 14 * $count)
[Array]::Copy($ico, 0, $list, 0, 6)
$pictures = @(for ($i = 0; $i -lt $count; $i++) {
    $entry = 6 + 16 * $i
    $size = [BitConverter]::ToInt32($ico, $entry + 8)
    $from = [BitConverter]::ToInt32($ico, $entry + 12)
    [Array]::Copy($ico, $entry, $list, 6 + 14 * $i, 12)
    [Array]::Copy([BitConverter]::GetBytes([uint16]($i + 1)), 0, $list, 6 + 14 * $i + 12, 2)
    $picture = New-Object byte[] $size
    [Array]::Copy($ico, $from, $picture, 0, $size)
    , $picture
})

Add-Type -Namespace BloodDesk -Name Resource -MemberDefinition @'
[DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
public static extern IntPtr BeginUpdateResource(string file, bool deleteOld);
[DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
public static extern bool UpdateResource(IntPtr update, IntPtr type, IntPtr name, ushort language, byte[] data, uint size);
[DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
public static extern bool UpdateResource(IntPtr update, IntPtr type, string name, ushort language, byte[] data, uint size);
[DllImport("kernel32", SetLastError = true)]
public static extern bool EndUpdateResource(IntPtr update, bool discard);
'@

$RT_ICON = [IntPtr]3
$RT_GROUP_ICON = [IntPtr]14
$RT_RCDATA = [IntPtr]10
$update = [BloodDesk.Resource]::BeginUpdateResource($exe, $false)
$ok = $update -ne [IntPtr]::Zero
for ($i = 0; $ok -and $i -lt $count; $i++) {
    $ok = [BloodDesk.Resource]::UpdateResource($update, $RT_ICON, [IntPtr]($i + 1), 0, $pictures[$i], $pictures[$i].Length)
}
$ok = $ok -and [BloodDesk.Resource]::UpdateResource($update, $RT_GROUP_ICON, [IntPtr]1, 0, $list, $list.Length)
foreach ($name in $parts.Keys) {
    $ok = $ok -and [BloodDesk.Resource]::UpdateResource($update, $RT_RCDATA, [string]$name, 0, $parts[$name], $parts[$name].Length)
}
$ok = $ok -and [BloodDesk.Resource]::EndUpdateResource($update, $false)
if (-not $ok) { throw "cannot put the icon and the virtual monitor in $exe (error $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))" }

Write-Output 'dist\BloodDesk.exe'
if (-not $Release) { return }

$inno = @((Get-Command iscc -ErrorAction SilentlyContinue).Source, "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") |
    Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
if (-not $inno) { throw 'Inno Setup 6 is missing' }
$version = (Select-String -Path src/update.blood -Pattern '^pub const VERSION: str = "(.*)"$').Matches[0].Groups[1].Value
& $inno /Qp "/DVersion=$version" scripts\setup.iss
if ($LASTEXITCODE) { throw "making the setup failed ($LASTEXITCODE)" }
Copy-Item $exe dist\BloodDesk-windows-portable.exe
Write-Output 'dist\BloodDesk-windows-setup.exe' 'dist\BloodDesk-windows-portable.exe'
