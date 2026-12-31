# Build the Windows release files in dist\:
#   planck-<version>-windows-x64.zip         the portable app folder
#   planck-<version>-windows-x64-setup.exe   with -Installer (Inno Setup 6)
#   planck-<version>-windows-x64.msi         with -Installer (WiX 5)
# each with its .sha256.
#
#   powershell -ExecutionPolicy Bypass -File scripts\bundle-windows.ps1 [-Installer]
#
# Signing: pass -SignCert <file.pfx> and -SignPassword, or set
# PLANCK_SIGN_CERT and PLANCK_SIGN_PASSWORD, and signtool signs the executables and
# both installers. Without a certificate nothing is signed, and SmartScreen
# warns on download.
param(
    [switch]$Installer,
    [string]$SignCert = $env:PLANCK_SIGN_CERT,
    [string]$SignPassword = $env:PLANCK_SIGN_PASSWORD
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Invoke-Checked([string]$what, [scriptblock]$block) {
    Write-Host "==> $what"
    & $block
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit $LASTEXITCODE)" }
}

function Write-Sha256([string]$path) {
    $hash = (Get-FileHash -Algorithm SHA256 $path).Hash.ToLower()
    Set-Content -Encoding ascii -NoNewline -Path "$path.sha256" -Value "$hash  $(Split-Path -Leaf $path)`n"
}

$versionMatch = Select-String -Path internal\version\version.go -Pattern '^var Version = "(.+)"$' | Select-Object -First 1
$version = if ($versionMatch) { $versionMatch.Matches[0].Groups[1].Value } else { '' }
if ($version -notmatch '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$') {
    throw "bad or missing version '$version' in internal\version\version.go"
}
# Outside a checkout, Windows PowerShell raises what git writes to stderr.
$commit = try { git rev-parse --short=12 HEAD 2>$null } catch { }
if (-not $commit) { $commit = 'unknown' }
$buildDate = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
$pkg = 'github.com/planckdotgg/planck/internal/version'
$ldflags = "-s -w -X $pkg.Commit=$commit -X $pkg.BuildDate=$buildDate"
# A release (PLANCK_OFFICIAL_BUILD=1, set by the Release workflow) sends its
# telemetry as a release, not as test signals. PLANCK_TELEMETRY_APP_ID is the
# TelemetryDeck App ID of the official app (internal\telemetry); without it
# the build sends no telemetry.
if ($env:PLANCK_OFFICIAL_BUILD -eq '1') { $ldflags += " -X $pkg.OfficialBuild=1" }
if ($env:PLANCK_TELEMETRY_APP_ID) { $ldflags += " -X github.com/planckdotgg/planck/internal/telemetry.DefaultAppID=$($env:PLANCK_TELEMETRY_APP_ID)" }

$env:CGO_ENABLED = '0'
$env:GOOS = 'windows'
$env:GOARCH = 'amd64'

$dist = if ($env:PLANCK_DIST_DIR) { $env:PLANCK_DIST_DIR } else { Join-Path $root 'dist' }
New-Item -ItemType Directory -Force $dist | Out-Null
$dist = (Resolve-Path $dist).Path
$app = Join-Path $dist 'windows-x64\Planck'
if (Test-Path $app) { Remove-Item -Recurse -Force $app }
New-Item -ItemType Directory -Force $app | Out-Null

# The .syso files are committed; generating them again here keeps a
# release correct even if a version bump forgot to.
Invoke-Checked 'icon and version resources' { go run .\scripts\winres generate }
$client = Join-Path $app 'planck-client.exe'
$hostExe = Join-Path $app 'planck-host.exe'
Invoke-Checked "planck-client $version" { go build -trimpath -tags mygo_noinspector "-ldflags=$ldflags -H=windowsgui" -o $client .\cmd\planck-client }
Invoke-Checked "planck-host $version" { go build -trimpath "-ldflags=$ldflags" -o $hostExe .\cmd\planck-host }
Invoke-Checked 'check planck-client resources' { go run .\scripts\winres check -version $version $client }
Invoke-Checked 'check planck-host resources' { go run .\scripts\winres check -version $version $hostExe }
Copy-Item LICENSE (Join-Path $app 'LICENSE.txt')
Copy-Item THIRD_PARTY_NOTICES.md $app

$signtool = $null
if ($SignCert) {
    if (-not (Test-Path $SignCert)) { throw "the signing certificate $SignCert does not exist" }
    $signtool = (Get-Command signtool.exe -ErrorAction SilentlyContinue).Source
    if (-not $signtool) {
        $signtool = (Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue | Sort-Object FullName | Select-Object -Last 1).FullName
    }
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
$stage = Join-Path $dist "windows-x64\$name"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
Copy-Item -Recurse $app $stage
if (Test-Path $zip) { Remove-Item -Force $zip }
Write-Host "==> $zip"
Compress-Archive -Path $stage -DestinationPath $zip
Remove-Item -Recurse -Force $stage
Write-Sha256 $zip

if ($Installer) {
    $numeric = ($version -split '[-+]', 2)[0]
    $helper = Join-Path $dist 'windows-x64\service-setup.exe'
    Invoke-Checked 'service setup' { go build -trimpath '-ldflags=-s -w -H=windowsgui' -o $helper .\scripts\service-setup }
    Sign-File $helper
    $iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
    if (-not $iscc) {
        $iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
    }
    if (-not $iscc) { throw 'Inno Setup 6 (ISCC.exe) was not found. Install it, or leave out -Installer.' }
    Invoke-Checked 'installer (Inno Setup)' {
        & $iscc /Qp "/DAppVersion=$version" "/DAppVersionNumeric=$numeric" "/DSourceDir=$app" "/DOutputDir=$dist" packaging\windows\Planck.iss
    }
    $setup = Join-Path $dist "$name-setup.exe"
    Sign-File $setup
    Write-Sha256 $setup
    Write-Host "==> installer: $setup"

    $wix = (Get-Command wix.exe -ErrorAction SilentlyContinue).Source
    if (-not $wix) { throw 'WiX 5 (wix.exe) was not found. Install it, or leave out -Installer.' }
    $msi = Join-Path $dist "$name.msi"
    Invoke-Checked 'installer (WiX)' {
        & $wix build -arch x64 -pdbtype none -d "AppVersionNumeric=$numeric" -d "SourceDir=$app" -o $msi packaging\windows\Planck.wxs
    }
    Sign-File $msi
    Write-Sha256 $msi
}
Get-ChildItem $dist -File | Format-Table Name, Length
