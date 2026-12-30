# Check a finished Blood bundle for Windows: the files, versions, resources,
# the headless window check, and a short stream from its host to its client
# over 127.0.0.1. The Windows twin of scripts/test-blood-bundle.sh.
#
#   powershell -ExecutionPolicy Bypass -File scripts\test-blood-bundle-windows.ps1 -Dist dist\blood [-Codec hevc]
#
# It runs copies from a folder of its own with a PATH of only the Windows
# folders, so anything missing from the bundle shows. The host streams a
# generated picture: no window, real settings, clipboard, sound or input.
param([string]$Dist = 'dist\blood', [string]$Codec = 'hevc')
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Dist = (Resolve-Path $Dist).Path
$zip = @(Get-Item (Join-Path $Dist 'planck-*-windows-x64.zip'))
if ($zip.Count -ne 1) { throw "want one zip in $Dist" }
$zip = $zip[0]
$work = Join-Path ([IO.Path]::GetTempPath()) ('planck-bundle-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory $work, "$work\home" | Out-Null
$saved = @{}
foreach ($n in 'PATH', 'APPDATA', 'LOCALAPPDATA', 'USERPROFILE') { $saved[$n] = [Environment]::GetEnvironmentVariable($n) }
$streamHost = $null
function Check([bool]$ok, [string]$what) {
    if (-not $ok) { throw "FAILED: $what" }
    Write-Output "ok: $what"
}
function Run([string]$exe, [string]$arguments, [int]$seconds, [string]$out) {
    $p = Start-Process $exe -ArgumentList $arguments -PassThru -NoNewWindow -RedirectStandardOutput $out -RedirectStandardError "$out.err"
    $null = $p.Handle
    if (-not $p.WaitForExit($seconds * 1000)) { $p.Kill(); throw "$(Split-Path -Leaf $exe) $arguments timed out" }
    return $p.ExitCode
}
try {
    foreach ($f in Get-Item (Join-Path $Dist 'planck-*') -Exclude *.sha256) {
        $want = (Get-Content "$($f.FullName).sha256" -Raw).Split(' ')[0]
        Check ((Get-FileHash $f.FullName).Hash -eq $want) "$($f.Name) matches its .sha256"
    }
    Expand-Archive $zip.FullName $work
    $bin = Join-Path $work $zip.BaseName
    $version = $zip.BaseName -replace '^planck-(.+)-windows-x64$', '$1'
    foreach ($f in 'planck-client.exe', 'planck-host.exe', 'LICENSE.txt', 'THIRD_PARTY_NOTICES.md', 'fonts\PlanckIcons.otf') { Check (Test-Path "$bin\$f") "has $f" }
    foreach ($f in 'OpenSSL-*', 'ngtcp2-*', 'Opus-*', 'Blood.txt', 'Blood-third-party-notices.md', 'Blood-Unicode.txt', 'MyGo.txt', 'Archivo-font.txt', 'Martian-Mono-font.txt') {
        if (-not (Test-Path "$bin\licenses\$f")) { throw "FAILED: has licenses\$f" }
    }
    Check (-not (Get-ChildItem $bin -Recurse -Include *.dll)) 'has every licence and no DLL'

    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    $env:USERPROFILE = "$work\home"; $env:APPDATA = "$work\home\Roaming"; $env:LOCALAPPDATA = "$work\home\Local"
    $full = @{}
    foreach ($name in 'planck-client', 'planck-host') {
        $info = (Get-Item "$bin\$name.exe").VersionInfo
        Check ($info.ProductName -eq 'Planck' -and $info.ProductVersion -eq $version -and $info.OriginalFilename -eq "$name.exe") "$name.exe says it is $($info.FileDescription) $($info.ProductVersion)"
        $code = Run "$bin\$name.exe" '-version' 30 "$work\$name.txt"
        $said = (Get-Content "$work\$name.txt" -Raw).Trim()
        Check ($code -eq 0 -and $said -match "^$name $([regex]::Escape($version)) \([^)]+\)$") $said
        $full[$name] = $said -replace "^$name ", ''
    }
    Check ($full['planck-client'] -eq $full['planck-host']) 'both programs come from one build'
    $code = Run "$bin\planck-client.exe" '-headless-smoke' 60 "$work\smoke.json"
    $smoke = (Get-Content "$work\smoke.json" -Raw).Trim()
    Check ($code -eq 0 -and $smoke.StartsWith('{"ok":true,') -and $smoke.Contains('"typefaces":true')) "headless window: $smoke"

    $port = Get-Random -Minimum 42000 -Maximum 49000
    $pin = '{0:d6}' -f (Get-Random -Maximum 1000000)
    $streamHost = Start-Process "$bin\planck-host.exe" -PassThru -NoNewWindow -RedirectStandardOutput "$work\host.log" -RedirectStandardError "$work\host.err" -ArgumentList (
        "-synth -width 1280 -height 720 -fps 60 -codec $Codec -listen 127.0.0.1:$port -media-port $($port + 1) -discovery-port 0 " +
        "-no-audio -no-input -no-tailscale -mic-device off -no-telemetry -clipboard off -vdd off -pin $pin -config `"$work\host`"")
    $end = (Get-Date).AddSeconds(20)
    while (-not (Test-Path "$work\host\host.ready") -and -not $streamHost.HasExited -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 100 }
    $code = Run "$bin\planck-client.exe" "-headless -no-tailscale -clipboard off -json -connect 127.0.0.1:$port -pin $pin -codec $Codec -no-audio -duration 5s -config `"$work\client`"" 40 "$work\client.json"
    $json = "$(Get-Content "$work\client.json" -Raw)"
    if ($code -ne 0 -or -not $json) {
        foreach ($f in 'host.log', 'host.err', 'client.json.err') { "$(Get-Content "$work\$f" -Raw)".Replace($pin, '<pin>') | Write-Output }
        throw "FAILED: the stream (exit $code)"
    }
    $frames = if ($json -match '"(?:frames_?decoded|decoded_?frames|frames)"\s*:\s*(\d+)') { [int]$matches[1] } else { 0 }
    Check ($frames -ge 200) "$frames pictures in 5 s from its host to its client"
} finally {
    if ($streamHost -and -not $streamHost.HasExited) { $streamHost.Kill(); $streamHost.WaitForExit() }
    foreach ($n in $saved.Keys) { [Environment]::SetEnvironmentVariable($n, $saved[$n]) }
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Output 'PASS'
