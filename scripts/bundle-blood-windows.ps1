# Build the Windows release files of the Blood port in dist\blood\, under the
# names of scripts\bundle-windows.ps1:
#   planck-<version>-windows-x64.zip         the portable app folder
#   planck-<version>-windows-x64-setup.exe   with -Installer (Inno Setup 6)
#   planck-<version>-windows-x64.msi         with -Installer (WiX 5)
# each with its .sha256.
#
#   powershell -ExecutionPolicy Bypass -File scripts\bundle-blood-windows.ps1 [-Installer]
#
# blood\cmd\planck_gui ships as planck-client.exe and holds the command line
# too, so there is one client, as with Go. The programs need nothing that is
# not part of Windows: scripts\build-blood-deps-windows.ps1's libraries and
# Microsoft's vcruntime are linked in, and this script fails on any other DLL.
#
# -Commit and -BuildDate replace git's commit and the time now. Signing works
# as in bundle-windows.ps1. PLANCK_DIST_DIR changes the output folder.
# BLOOD_JOBS sets the compile jobs (default 4, or 1 with under 8 GB free).
param(
    [switch]$Installer,
    [string]$Commit,
    [string]$BuildDate = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ'),
    [string]$SignCert = $env:PLANCK_SIGN_CERT,
    [string]$SignPassword = $env:PLANCK_SIGN_PASSWORD
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
. (Join-Path $PSScriptRoot 'blood-windows-env.ps1')

function Invoke-Checked([string]$what, [scriptblock]$block) {
    Write-Host "==> $what"
    & $block | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit $LASTEXITCODE)" }
}
function Write-Sha256([string]$path) {
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLower()
    Set-Content -Encoding ascii -NoNewline -LiteralPath "$path.sha256" -Value "$hash  $(Split-Path -Leaf $path)`n"
}

# What Windows 10 2004 has: its API sets and these system libraries.
$windowsDlls = @'
advapi32 avrt bcrypt cfgmgr32 comctl32 comdlg32 crypt32 d3d11 d3d12 d3dcompiler_47 dcomp dwmapi dwrite dxgi
gdi32 imm32 iphlpapi kernel32 ntdll ole32 oleaut32 powrprof propsys rpcrt4 setupapi shcore shell32 shlwapi
user32 userenv uxtheme version winmm ws2_32 wtsapi32 xinput1_4
'@ -split '\s+' | ForEach-Object { "$_.dll" }
function Assert-OnlyWindowsDlls([string]$exe) {
    $dlls = dumpbin.exe /nologo /dependents $exe | ForEach-Object { if ($_ -match '^\s+(\S+\.dll)\s*$') { $matches[1].ToLower() } }
    if (-not $dlls) { throw "could not read what $exe loads" }
    $other = $dlls | Where-Object { $_ -notlike 'api-ms-win-*' -and $_ -notin $windowsDlls }
    if ($other) { throw "$(Split-Path -Leaf $exe) needs $($other -join ', '), which Windows does not have" }
    Write-Host "    $(Split-Path -Leaf $exe) loads $(@($dlls).Count) DLLs, all part of Windows"
}

$version = (Select-String -Path internal\version\version.go -Pattern '^var Version = "(.+)"$' | Select-Object -First 1).Matches[0].Groups[1].Value
if (-not $version) { throw 'no version in internal\version\version.go' }
if (-not (Select-String -Path blood\pkg\version\version.blood -SimpleMatch "pub fn version() -> str { `"$version`" }" -Quiet)) {
    throw "blood\pkg\version\version.blood does not have $version, the version in internal\version\version.go"
}
if (-not $Commit) { $Commit = try { git rev-parse --short=12 HEAD 2>$null } catch { } }
if (-not $Commit) { $Commit = 'unknown' }
if ($Commit -notmatch '^[0-9A-Za-z._-]+$') { throw "bad commit '$Commit'" }
if ($BuildDate -notmatch '^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$') { throw "bad build date '$BuildDate'" }
# As in bundle-windows.ps1: PLANCK_OFFICIAL_BUILD=1 marks a published build, and
# without the official app's TelemetryDeck App ID the programs send no telemetry.
$official = if ($env:PLANCK_OFFICIAL_BUILD -eq '1') { '1' } else { '' }
$appId = "$env:PLANCK_TELEMETRY_APP_ID"
if ($appId -notmatch '^[0-9A-Za-z-]*$') { throw 'PLANCK_TELEMETRY_APP_ID is not an App ID' }
$bloodInfo = Resolve-BloodToolchain $root
$blood = $bloodInfo.Exe
$toolchain = $bloodInfo.Root

$deps = & (Join-Path $PSScriptRoot 'build-blood-deps-windows.ps1') | Select-Object -Last 1
Import-VisualStudio

$dist = if ($env:PLANCK_DIST_DIR) { $env:PLANCK_DIST_DIR } else { Join-Path $root 'dist\blood' }
New-Item -ItemType Directory -Force $dist | Out-Null
$dist = (Resolve-Path -LiteralPath $dist).Path
$stage = Join-Path $dist 'windows-x64'
$app = Join-Path $stage 'Planck'
if (Test-Path -LiteralPath $app) { Remove-Item -Recurse -Force -LiteralPath $app }
New-Item -ItemType Directory -Force $app, "$app\licenses", "$app\fonts" | Out-Null
$work = Join-Path $dist ('.windows-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory $work, "$work\crt" | Out-Null

$client = Join-Path $app 'planck-client.exe'
$hostExe = Join-Path $app 'planck-host.exe'
$helper = Join-Path $stage 'service-setup.exe'
$saved = @{}
foreach ($n in 'PATH', 'INCLUDE', 'CPATH', 'LIB', '_LINK_', 'BLOOD_JOBS', 'BLOOD_CPU') { $saved[$n] = [Environment]::GetEnvironmentVariable($n) }
try {
    $env:Path = "$(Split-Path -Parent $blood);$env:Path"
    # Stamp a copy, never the checkout: Blood has no -ldflags -X. The twin of
    # scripts/stamp-blood-version.sh.
    $src = Join-Path $work 'src'
    foreach ($p in 'blood', 'assets', 'workspace.blood', 'package.lock', 'pkg\decode\vt\testdata', 'pkg\pyrowave\shaders\msl\decode.metal') {
        New-Item -ItemType Directory -Force (Split-Path -Parent (Join-Path $src $p)) | Out-Null
        Copy-Item -Recurse $p (Join-Path $src $p)
    }
    foreach ($pair in @(@('version', 'COMMIT', $Commit), @('version', 'BUILD_DATE', $BuildDate),
            @('version', 'OFFICIAL', $official), @('telemetry', 'APP_ID', $appId))) {
        $stamp = Join-Path $src "blood\pkg\$($pair[0])\stamp.blood"
        $text = [IO.File]::ReadAllText($stamp)
        $line = "(?m)^const $($pair[1]): str = `".*`"(?=\r?$)"
        if (-not [regex]::IsMatch($text, $line)) { throw "$stamp has no $($pair[1]) line to stamp" }
        [IO.File]::WriteAllText($stamp, [regex]::Replace($text, $line, "const $($pair[1]): str = `"$($pair[2])`""))
    }
    $full = "$version ($Commit, $BuildDate)"

    $env:INCLUDE = "$deps\include;$deps\include\opus;$env:INCLUDE"
    $env:CPATH = "$deps\include;$deps\include\opus"
    $env:LIB = "$deps\lib;$env:LIB"
    # As in bundle-blood-linux.sh: any x86-64 CPU, not only one with AVX2.
    $env:BLOOD_CPU = 'x86-64'
    if (-not $env:BLOOD_JOBS) {
        $env:BLOOD_JOBS = if ((Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory -gt 8MB) { '4' } else { '1' }
    }
    # Blood names vcruntime.lib, whose DLL is not part of Windows. The static
    # one under that name comes first; the rest of the C runtime is Windows's.
    Copy-Item -LiteralPath (Join-Path $env:VCToolsInstallDir 'lib\x64\libvcruntime.lib') -Destination "$work\crt\vcruntime.lib"
    $env:LIB = "$work\crt;$env:LIB"

    # Makes the locked UI toolkit a member of the stamped copy, as scripts/build-blood-gui-linux.sh
    # does, and adds our part to its window code. The package store stays as it is.
    function Add-ToolkitParts {
        $lock = [IO.File]::ReadAllText((Join-Path $src 'package.lock'))
        $parts = [regex]::Matches($lock, 'hash: "blake3:([0-9a-f]{64})"\s+path: "(pkg/(?:abi|ui(?:/[a-z_]+)?))"')
        if ($parts.Count -ne 7) { throw "package.lock has $($parts.Count) parts of the toolkit instead of 7" }
        foreach ($m in $parts) {
            $to = Join-Path $src $m.Groups[2].Value
            New-Item -ItemType Directory -Force $to | Out-Null
            Get-ChildItem -LiteralPath (Join-Path $src ".blood\pkgs\$($m.Groups[1].Value)") -Force |
                Copy-Item -Recurse -Force -Destination $to
        }
        Get-ChildItem -Recurse -File -LiteralPath (Join-Path $src 'pkg\ui') | ForEach-Object { $_.IsReadOnly = $false }
        foreach ($pair in @(@('d3d12_win.c', 'toolkit_gpu_win.h'), @('shell_win.c', 'toolkit_shell_win.h'))) {
            $code = Join-Path $src "pkg\ui\win\$($pair[0])"
            [IO.File]::AppendAllText($code, "`n" + [IO.File]::ReadAllText((Join-Path $src "blood\cmd\planck_gui\$($pair[1])")))
        }
        $edits = @(
            @('workspace.blood', '"blood/cmd/*"', '"blood/cmd/*", "pkg/**"'),
            # The package store leaves out what only the toolkit's own tests need.
            @('pkg\ui\package.blood', '    test_deps: [Dep { name: "verify" }]', ''))
        $desktop = 'blood\cmd\planck_gui\package.blood', 'blood\pkg\ui_app\package.blood'
        $ui = $desktop + 'blood\pkg\mobile_ui\package.blood'
        $ios = 'blood\cmd\planck_ios\package.blood'
        if (Test-Path -LiteralPath (Join-Path $src $ios)) { $ui += $ios }
        foreach ($p in $ui) {
            $edits += , @($p, 'name: "ui", source: .Blood, allow_ffi: true, allow_callbacks: ["blood_ui_live_relayout_cb"]', 'name: "ui", allow_ffi: true')
        }
        foreach ($p in $desktop) {
            $edits += , @($p, 'name: "ui.tokens", source: .Blood', 'name: "ui.tokens"')
        }
        foreach ($e in $edits) {
            $file = Join-Path $src $e[0]
            $text = [IO.File]::ReadAllText($file)
            if (-not $text.Contains($e[1])) { throw "$file has no '$($e[1])' to replace" }
            [IO.File]::WriteAllText($file, $text.Replace($e[1], $e[2]))
        }
        # Nothing comes from the store any more.
        Remove-Item -LiteralPath (Join-Path $src 'package.lock')
    }

    # The linker reads extra options from _LINK_; Blood takes none for them.
    function Build-Program([string]$what, [string]$entry, [string]$out, [string]$link) {
        Push-Location -LiteralPath $src
        try {
            $env:_LINK_ = $link
            Invoke-Checked $what { & $blood build --release $entry -o $out }
        } finally {
            $env:_LINK_ = $null
            Pop-Location
        }
        Assert-OnlyWindowsDlls $out
    }
    Push-Location -LiteralPath $src
    try { Invoke-Checked 'fetch the locked packages' { & $blood pkg fetch } } finally { Pop-Location }
    Add-ToolkitParts
    $winres = Join-Path $work 'winres.exe'
    Build-Program 'resource tool' 'blood/cmd/planck_winres' $winres ''
    # What a static OpenSSL uses of Windows. A window program has no console.
    $openssl = 'crypt32.lib advapi32.lib user32.lib'
    $noConsole = '/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup'
    Build-Program "planck-client $version" 'blood/cmd/planck_gui' $client "$openssl $noConsole"
    Build-Program "planck-host $version" 'blood/cmd/planck_host' $hostExe $openssl
    # Blood links its own name and version into every program; replace them.
    Invoke-Checked 'icon and version resources' { cmd.exe /d /c "`"$winres`" apply assets\planck-windows.ico `"$client`" `"$hostExe`" 2>&1" }
    Invoke-Checked 'check the resources' { cmd.exe /d /c "`"$winres`" check `"$client`" `"$hostExe`" 2>&1" }
    if ($Installer) { Build-Program 'service setup' 'blood/cmd/planck_service_setup' $helper $noConsole }
    foreach ($exe in $client, $hostExe) {
        $name = [IO.Path]::GetFileNameWithoutExtension($exe)
        $said = "$(cmd.exe /d /c "`"$exe`" -version")"
        if ($said -ne "$name $full") { throw "$name -version is wrong: $said" }
    }
} finally {
    foreach ($n in $saved.Keys) { [Environment]::SetEnvironmentVariable($n, $saved[$n]) }
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}

Copy-Item LICENSE (Join-Path $app 'LICENSE.txt')
Copy-Item THIRD_PARTY_NOTICES.md $app
Copy-Item assets\fonts\*.ttf, assets\fonts\*.otf "$app\fonts"
# The twin of scripts/blood-licenses.sh.
Get-ChildItem -LiteralPath "$deps\licenses" -File | Copy-Item -Destination "$app\licenses"
foreach ($pair in @(
        @("$toolchain\LICENSE", 'Blood.txt'), @("$toolchain\THIRD-PARTY-NOTICES.md", 'Blood-third-party-notices.md'),
        @("$toolchain\UNICODE-LICENSE.txt", 'Blood-Unicode.txt'), @('third_party\mygo\LICENSE', 'MyGo.txt'),
        @('assets\fonts\OFL-Archivo.txt', 'Archivo-font.txt'), @('assets\fonts\OFL-MartianMono.txt', 'Martian-Mono-font.txt'))) {
    Copy-Item -LiteralPath $pair[0] -Destination (Join-Path "$app\licenses" $pair[1])
}

$signtool = $null
if ($SignCert) {
    if (-not (Test-Path -LiteralPath $SignCert)) { throw "the signing certificate $SignCert does not exist" }
    $signtool = (Get-Command signtool.exe -ErrorAction SilentlyContinue).Source
    if (-not $signtool) { throw 'a signing certificate was given, but signtool.exe was not found' }
} else {
    Write-Warning 'No signing certificate: the executables and installers are not signed, and SmartScreen will warn.'
}
function Sign-File([string]$path) {
    if (-not $signtool) { return }
    Invoke-Checked "sign $(Split-Path -Leaf $path)" {
        & $signtool sign /f $SignCert /p $SignPassword /fd sha256 /tr http://timestamp.digicert.com /td sha256 $path
    }
}
Sign-File $client
Sign-File $hostExe

$name = "planck-$version-windows-x64"
$zip = Join-Path $dist "$name.zip"
$folder = Join-Path $stage $name
if (Test-Path -LiteralPath $folder) { Remove-Item -Recurse -Force -LiteralPath $folder }
Copy-Item -Recurse -LiteralPath $app -Destination $folder
if (Test-Path -LiteralPath $zip) { Remove-Item -Force -LiteralPath $zip }
Write-Host "==> $zip"
# Compress-Archive interprets brackets in the destination as wildcards
# even with -LiteralPath. Include the versioned folder in the archive.
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($folder, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)
Remove-Item -Recurse -Force -LiteralPath $folder
Write-Sha256 $zip

if ($Installer) {
    Sign-File $helper
    $numeric = ($version -split '[-+]', 2)[0]
    $iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
    if (-not $iscc) {
        $iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    }
    if (-not $iscc) { throw 'Inno Setup 6 (ISCC.exe) was not found. Install it, or leave out -Installer.' }
    Invoke-Checked 'installer (Inno Setup)' {
        & $iscc /Qp "/DAppVersion=$version" "/DAppVersionNumeric=$numeric" "/DSourceDir=$app" "/DOutputDir=$dist" '/DLicensesDir=licenses' packaging\windows\Planck.iss
    }
    $setup = Join-Path $dist "$name-setup.exe"
    Sign-File $setup
    Write-Sha256 $setup

    $msi = Join-Path $dist "$name.msi"
    Invoke-Checked 'installer (WiX)' {
        wix build -arch x64 -pdbtype none -d "AppVersionNumeric=$numeric" -d "SourceDir=$app" -d 'LicensesDir=licenses' -o $msi packaging\windows\Planck.wxs
    }
    Sign-File $msi
    Write-Sha256 $msi
}
Get-ChildItem -LiteralPath $dist -File | Format-Table Name, Length | Out-Host
