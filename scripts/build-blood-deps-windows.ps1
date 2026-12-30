# Build the libraries a Blood release links into planck-client.exe and
# planck-host.exe on Windows, and print the folder they are in. The Windows
# twin of scripts/build-blood-deps.sh, whose versions and SHA-256 pins it reads.
#
#   powershell -ExecutionPolicy Bypass -File scripts\build-blood-deps-windows.ps1
#
# OpenSSL, ngtcp2 and Opus become static libraries, so a release carries no DLL
# and depends on no OpenSSL installed on the build or the user's machine. The
# result is kept in PLANCK_DEPS_ROOT (default ~\.local\share\toolbox\planck)\
# blood-deps-windows-x86_64-<hash of both scripts> and reused. It takes about
# ten minutes once, as OpenSSL's Windows makefile runs one job.
#
# Needs Visual Studio's C++ tools (with its CMake and Ninja) and Perl. NASM is
# fetched, pinned, for the length of the build.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
. (Join-Path $PSScriptRoot 'blood-windows-env.ps1')
$nasmVersion = '2.16.03'
$nasmSha = '3ee4782247bcb874378d02f7eab4e294a84d3d15f3f6ee2de2f47a46aa7226e6'

$twin = Join-Path $PSScriptRoot 'build-blood-deps.sh'
$pins = @{}
foreach ($m in Select-String -LiteralPath $twin -Pattern '^(openssl|ngtcp2|opus)(_sha)?=([0-9a-f.]+)$') {
    $pins[$m.Matches[0].Groups[1].Value + $m.Matches[0].Groups[2].Value] = $m.Matches[0].Groups[3].Value
}
if ($pins.Count -ne 6) { throw "$twin does not pin OpenSSL, ngtcp2 and Opus as expected" }

$both = [IO.File]::ReadAllText($PSCommandPath) + [IO.File]::ReadAllText($twin)
$sha = [Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($both.Replace("`r", '')))
$hash = -join ($sha[0..5] | ForEach-Object { $_.ToString('x2') })
$root = if ($env:PLANCK_DEPS_ROOT) { $env:PLANCK_DEPS_ROOT } else { Join-Path $env:USERPROFILE '.local\share\toolbox\planck' }
$prefix = Join-Path $root "blood-deps-windows-x86_64-$hash"
if (Test-Path -LiteralPath (Join-Path $prefix '.complete')) { return $prefix }

Import-VisualStudio
# Git's Perl can't configure OpenSSL for Microsoft's compiler.
$perl = Get-Command perl.exe -All -ErrorAction SilentlyContinue | Where-Object { (& $_.Source -e 'print $^O') -eq 'MSWin32' } | Select-Object -First 1
if (-not $perl) { throw 'OpenSSL needs a Windows Perl, such as Strawberry Perl, on PATH' }

New-Item -ItemType Directory -Force $root | Out-Null
$work = Join-Path $root ('.blood-deps.' + [guid]::NewGuid().ToString('N').Substring(0, 8))
$stage = Join-Path $work 'out'
New-Item -ItemType Directory $work, $stage, "$stage\include", "$stage\lib", "$stage\licenses" | Out-Null

function Get-Pinned([string]$url, [string]$want, [string]$name) {
    Write-Host "==> fetch $url"
    $file = Join-Path $work $name
    Invoke-WebRequest -UseBasicParsing $url -OutFile $file
    if ((Get-FileHash -Algorithm SHA256 $file).Hash -ne $want) { throw "$url does not have the pinned SHA-256" }
    return $file
}
function Invoke-Logged([string]$what, [string]$dir, [string]$command) {
    Write-Host "==> $what"
    $log = Join-Path $work 'build.log'
    # Through cmd: Windows PowerShell makes an error of a native program's stderr.
    # The brackets send all of a && chain to the log, not only its last part.
    cmd.exe /d /c "(cd /d `"$dir`" && $command) > `"$log`" 2>&1"
    if ($LASTEXITCODE -ne 0) {
        Get-Content $log -Tail 40 | Write-Host
        throw "$what failed (exit $LASTEXITCODE)"
    }
}
try {
    $openssl = $pins['openssl']; $ngtcp2 = $pins['ngtcp2']; $opus = $pins['opus']
    $archives = @{
        openssl = Get-Pinned "https://github.com/openssl/openssl/releases/download/openssl-$openssl/openssl-$openssl.tar.gz" $pins['openssl_sha'] 'openssl.tgz'
        ngtcp2  = Get-Pinned "https://github.com/ngtcp2/ngtcp2/releases/download/v$ngtcp2/ngtcp2-$ngtcp2.tar.gz" $pins['ngtcp2_sha'] 'ngtcp2.tgz'
        opus    = Get-Pinned "https://downloads.xiph.org/releases/opus/opus-$opus.tar.gz" $pins['opus_sha'] 'opus.tgz'
    }
    $nasm = Get-Pinned "https://www.nasm.us/pub/nasm/releasebuilds/$nasmVersion/win64/nasm-$nasmVersion-win64.zip" $nasmSha 'nasm.zip'
    Expand-Archive $nasm (Join-Path $work 'nasm')
    $env:PATH = "$(Join-Path $work "nasm\nasm-$nasmVersion");$env:PATH"
    foreach ($lib in $archives.Keys) {
        New-Item -ItemType Directory (Join-Path $work $lib) | Out-Null
        & "$env:SystemRoot\System32\tar.exe" -xzf $archives[$lib] -C (Join-Path $work $lib) --strip-components=1
        if ($LASTEXITCODE -ne 0) { throw "could not unpack $lib" }
    }

    # no-autoload-config: the program must not read an openssl.cnf that belongs
    # to another OpenSSL version on the user's machine.
    $src = Join-Path $work 'openssl'
    Invoke-Logged "configure OpenSSL $openssl" $src "`"$($perl.Source)`" Configure VC-WIN64A no-shared no-module no-tests no-apps no-docs no-autoload-config"
    Invoke-Logged "OpenSSL $openssl" $src 'nmake /nologo /s build_libs'
    Copy-Item -Recurse "$src\include\openssl" "$stage\include\openssl"
    Get-ChildItem "$stage\include\openssl" -Filter *.in | Remove-Item
    Copy-Item "$src\libssl.lib", "$src\libcrypto.lib" "$stage\lib"

    $cmake = 'cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL'
    # A static OpenSSL needs crypt32 to link, which ngtcp2's own check for its
    # QUIC calls does not know, so answer it: every OpenSSL since 3.5 has them.
    Invoke-Logged "ngtcp2 $ngtcp2" (Join-Path $work 'ngtcp2') ("$cmake -S . -B out -DENABLE_LIB_ONLY=ON -DBUILD_TESTING=OFF -DENABLE_STATIC_LIB=ON -DENABLE_SHARED_LIB=OFF " +
        "-DENABLE_OPENSSL=ON -DHAVE_SSL_SET_QUIC_TLS_CBS=1 -DOPENSSL_USE_STATIC_LIBS=ON `"-DOPENSSL_ROOT_DIR=$stage`" `"-DCMAKE_INSTALL_PREFIX=$work\ngtcp2-out`" && cmake --build out && cmake --install out")
    Copy-Item -Recurse "$work\ngtcp2-out\include\ngtcp2" "$stage\include\ngtcp2"
    foreach ($name in 'ngtcp2', 'ngtcp2_crypto_ossl') {
        $built = Get-ChildItem "$work\ngtcp2-out\lib" -Recurse -File | Where-Object { $_.Name -in "$name.lib", "${name}_static.lib" } | Select-Object -First 1
        if (-not $built) { throw "ngtcp2 did not build $name" }
        Copy-Item $built.FullName "$stage\lib\$name.lib"
    }
    Invoke-Logged "Opus $opus" (Join-Path $work 'opus') ("$cmake -S . -B out -DOPUS_BUILD_SHARED_LIBRARY=OFF -DOPUS_BUILD_TESTING=OFF -DOPUS_BUILD_PROGRAMS=OFF " +
        "`"-DCMAKE_INSTALL_PREFIX=$work\opus-out`" && cmake --build out && cmake --install out")
    Copy-Item -Recurse "$work\opus-out\include\opus" "$stage\include\opus"
    Copy-Item "$work\opus-out\lib\opus.lib" "$stage\lib"

    Copy-Item "$src\LICENSE.txt" "$stage\licenses\OpenSSL-$openssl.txt"
    Copy-Item "$work\ngtcp2\COPYING" "$stage\licenses\ngtcp2-$ngtcp2.txt"
    Copy-Item "$work\opus\COPYING" "$stage\licenses\Opus-$opus.txt"
    Set-Content "$stage\.complete" ''
    if (-not (Test-Path -LiteralPath $prefix)) { Move-Item $stage $prefix }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "==> $prefix"
return $prefix
