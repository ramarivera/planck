# Check a finished Blood bundle for Windows: the files, versions, resources,
# optional installer packages (.msi and -setup.exe), the headless window check,
# and a short stream from its host to its client over 127.0.0.1. The Windows
# twin of scripts/test-blood-bundle.sh.
#
#   powershell -ExecutionPolicy Bypass -File scripts\test-blood-bundle-windows.ps1 -Dist dist\blood [-Codec hevc]
#
# It runs copies from a folder of its own with a PATH of only the Windows
# folders, so anything missing from the bundle shows. Installer checks are
# read-only / administrative-extract only and never install or touch machine or
# user state. The host streams a generated picture: no window, real settings,
# clipboard, sound or input.
param([string]$Dist = 'dist\blood', [string]$Codec = 'hevc')
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Dist = (Resolve-Path $Dist).Path
$zip = @(Get-ChildItem -LiteralPath $Dist -File -Filter 'planck-*-windows-x64.zip')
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
function Query-MsiRows($db, [string]$sql, [switch]$Optional) {
    try {
        $view = $db.GetType().InvokeMember('OpenView', 'InvokeMethod', $null, $db, ([object[]]@([string]$sql)))
    } catch {
        if ($Optional) { return }
        throw
    }
    try {
        [void]$view.GetType().InvokeMember('Execute', 'InvokeMethod', $null, $view, $null)
        while ($true) {
            $rec = $view.GetType().InvokeMember('Fetch', 'InvokeMethod', $null, $view, $null)
            if ($null -eq $rec) { break }
            $fc = $rec.GetType().InvokeMember('FieldCount', 'GetProperty', $null, $rec, $null)
            $vals = @(for ($i = 1; $i -le $fc; $i++) {
                $rec.GetType().InvokeMember('StringData', 'GetProperty', $null, $rec, ([object[]]@([int]$i)))
            })
            [pscustomobject]@{ Cols = $vals }
        }
    } finally {
        [void]$view.GetType().InvokeMember('Close', 'InvokeMethod', $null, $view, $null)
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
    }
}
function Get-FileManifest([string]$rootDir) {
    $map = @{}
    foreach ($file in Get-ChildItem -LiteralPath $rootDir -Recurse -File) {
        $rel = $file.FullName.Substring($rootDir.Length + 1).ToLowerInvariant()
        $map[$rel] = (Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName).Hash.ToLowerInvariant()
    }
    return $map
}
try {
    if ($zip.BaseName -notmatch '^planck-([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?(?:\+[0-9A-Za-z.-]+)?)-windows-x64$') {
        throw "FAILED: unexpected Windows bundle filename '$($zip.Name)'"
    }
    $version = $matches[1]
    $numericVersion = ($version -split '[-+]', 2)[0]
    Check $true "bundle version $version (numeric $numericVersion)"

    $artifacts = @($zip)
    foreach ($suffix in '-setup.exe', '.msi') {
        $candidate = Join-Path $Dist "$($zip.BaseName)$suffix"
        if (Test-Path -LiteralPath $candidate) { $artifacts += Get-Item -LiteralPath $candidate }
    }
    foreach ($f in $artifacts) {
        $shaFile = "$($f.FullName).sha256"
        Check (Test-Path -LiteralPath $shaFile) "$($f.Name) has .sha256"
        $line = "$(Get-Content -LiteralPath $shaFile -Raw)".Trim()
        Check ($line -match '^([0-9a-fA-F]{64})\s+\*?(.+)$') "$($f.Name).sha256 has valid format"
        $wantHash = $matches[1].ToLowerInvariant()
        $wantName = $matches[2].Trim()
        $gotHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $f.FullName).Hash.ToLowerInvariant()
        Check ($gotHash -eq $wantHash -and $wantName -eq $f.Name) "$($f.Name) matches its .sha256"
    }

    Expand-Archive -LiteralPath $zip.FullName -DestinationPath $work
    $bin = Join-Path $work $zip.BaseName
    $requiredFiles = @(
        'planck-client.exe',
        'planck-host.exe',
        'LICENSE.txt',
        'THIRD_PARTY_NOTICES.md',
        'fonts\Archivo-ExpandedSemiBold.ttf',
        'fonts\Archivo-Medium.ttf',
        'fonts\Archivo-Regular.ttf',
        'fonts\Archivo-SemiBold.ttf',
        'fonts\MartianMono-SemiCondensed.ttf',
        'fonts\MartianMono-SemiCondensedMedium.ttf',
        'fonts\PlanckIcons.otf'
    )
    foreach ($f in $requiredFiles) {
        $p = Join-Path $bin $f
        Check ((Test-Path -LiteralPath $p) -and (Get-Item -LiteralPath $p).Length -gt 0) "has $f"
    }
    foreach ($f in 'OpenSSL-*.txt', 'ngtcp2-*.txt', 'Opus-*.txt', 'Blood.txt', 'Blood-third-party-notices.md', 'Blood-Unicode.txt', 'MyGo.txt', 'Archivo-font.txt', 'Martian-Mono-font.txt') {
        $found = @(Get-ChildItem -LiteralPath "$bin\licenses" -File -Filter $f -ErrorAction SilentlyContinue)
        if ($found.Count -ne 1 -or $found[0].Length -eq 0) { throw "FAILED: has licenses\$f" }
    }
    Check (-not (Get-ChildItem -LiteralPath $bin -Recurse -Filter '*.dll')) 'has every licence and no DLL'

    $setupPath = Join-Path $Dist "$($zip.BaseName)-setup.exe"
    if (Test-Path -LiteralPath $setupPath) {
        $setupInfo = (Get-Item -LiteralPath $setupPath).VersionInfo
        $setupProduct = "$($setupInfo.ProductName)".Trim()
        $setupVersion = "$($setupInfo.ProductVersion)".Trim()
        $setupFileVer = "$($setupInfo.FileVersion)".Trim()
        $setupCompany = "$($setupInfo.CompanyName)".Trim()
        $fileVerOk = ($setupFileVer -eq $numericVersion) -or ($setupFileVer -eq "$numericVersion.0")
        Check ($setupProduct -eq 'Planck' -and $setupCompany -eq 'Planck' -and $setupVersion -eq $version -and $fileVerOk) "Inno setup.exe metadata ($setupProduct $setupVersion / file $setupFileVer)"
    }

    $msiPath = Join-Path $Dist "$($zip.BaseName).msi"
    if (Test-Path -LiteralPath $msiPath) {
        $wi = New-Object -ComObject WindowsInstaller.Installer
        $db = $wi.GetType().InvokeMember('OpenDatabase', 'InvokeMethod', $null, $wi, ([object[]]@([string]$msiPath, [int]0)))
        try {
            $props = @{}
            foreach ($row in Query-MsiRows $db 'SELECT Property, Value FROM `Property`') { $props[$row.Cols[0]] = $row.Cols[1] }
            Check ($props['ProductName'] -eq 'Planck' -and $props['Manufacturer'] -eq 'Planck' -and $props['ALLUSERS'] -eq '1') 'MSI product and per-machine properties'
            Check ($props['ProductVersion'] -eq $numericVersion) "MSI ProductVersion is $numericVersion"
            Check ($props['UpgradeCode'] -eq '{026EE7B9-2E3C-4DED-B0F8-C504014DC068}') 'MSI UpgradeCode matches Planck'
            $iconName = $props['ARPPRODUCTICON']
            $icons = @(foreach ($row in Query-MsiRows $db 'SELECT Name FROM `Icon`' -Optional) { $row.Cols[0] })
            $shortcutHasIcon = $false
            foreach ($row in Query-MsiRows $db 'SELECT Shortcut, Icon_ FROM `Shortcut`' -Optional) {
                if ($row.Cols[0] -eq 'PlanckShortcut' -and $row.Cols[1] -and ($row.Cols[1] -in $icons)) { $shortcutHasIcon = $true }
            }
            Check ([bool]$iconName -and ($iconName -in $icons) -and $shortcutHasIcon) "MSI icon ($iconName) wired to ARP and Start Menu shortcut"
            $sameVerUpgrade = $false
            foreach ($row in Query-MsiRows $db 'SELECT ActionProperty, Attributes FROM `Upgrade`' -Optional) {
                if ($row.Cols[0] -eq 'WIX_UPGRADE_DETECTED' -and (([int]$row.Cols[1]) -band 512) -ne 0) { $sameVerUpgrade = $true }
            }
            Check $sameVerUpgrade 'MSI allows same-version upgrades for prereleases'
            $binaries = @(foreach ($row in Query-MsiRows $db 'SELECT Name FROM `Binary`' -Optional) { $row.Cols[0] })
            Check ('ServiceSetup' -in $binaries) 'MSI embeds ServiceSetup binary'
        } finally {
            [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($db)
            [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($wi)
        }

        $msiWork = Join-Path $work 'msi'
        New-Item -ItemType Directory -Path $msiWork | Out-Null
        $msiProc = Start-Process 'msiexec.exe' -ArgumentList "/a `"$msiPath`" /qn TARGETDIR=`"$msiWork`"" -PassThru -NoNewWindow
        $null = $msiProc.Handle
        if (-not $msiProc.WaitForExit(120000)) { $msiProc.Kill(); throw 'msiexec /a timed out' }
        Check ($msiProc.ExitCode -eq 0) 'MSI administrative extract succeeds'
        $msiApp = Join-Path $msiWork 'PFiles64\Planck'
        Check (Test-Path -LiteralPath $msiApp) 'MSI extracts to PFiles64\Planck'
        $zipManifest = Get-FileManifest $bin
        $msiManifest = Get-FileManifest $msiApp
        $missing = @($zipManifest.Keys | Where-Object { -not $msiManifest.ContainsKey($_) })
        $extra = @($msiManifest.Keys | Where-Object { -not $zipManifest.ContainsKey($_) })
        $mismatch = @($zipManifest.Keys | Where-Object { $msiManifest.ContainsKey($_) -and $zipManifest[$_] -ne $msiManifest[$_] })
        Check ($missing.Count -eq 0 -and $extra.Count -eq 0 -and $mismatch.Count -eq 0) "MSI and zip ship identical $($zipManifest.Count) files"
    }

    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    $env:USERPROFILE = "$work\home"; $env:APPDATA = "$work\home\Roaming"; $env:LOCALAPPDATA = "$work\home\Local"
    $full = @{}
    $descriptions = @{ 'planck-client' = 'Planck'; 'planck-host' = 'Planck Host' }
    foreach ($name in 'planck-client', 'planck-host') {
        $info = (Get-Item "$bin\$name.exe").VersionInfo
        Check ($info.ProductName -eq 'Planck' -and $info.ProductVersion -eq $version -and $info.FileVersion -eq $version -and $info.FileDescription -eq $descriptions[$name] -and $info.OriginalFilename -eq "$name.exe") "$name.exe says it is $($info.FileDescription) $($info.ProductVersion)"
        $code = Run "$bin\$name.exe" '-version' 30 "$work\$name.txt"
        $said = "$(Get-Content "$work\$name.txt" -Raw)".Trim()
        Check ($code -eq 0 -and $said -match "^$name $([regex]::Escape($version)) \([^)]+\)$") $said
        $full[$name] = $said -replace "^$name ", ''
    }
    Check ($full['planck-client'] -eq $full['planck-host']) 'both programs come from one build'
    $code = Run "$bin\planck-client.exe" '-headless-smoke' 60 "$work\smoke.json"
    $smoke = "$(Get-Content "$work\smoke.json" -Raw)".Trim()
    Check ($code -eq 0 -and $smoke.StartsWith('{"ok":true,') -and $smoke.Contains('"typefaces":true')) "headless window: $smoke"

    $port = Get-Random -Minimum 42000 -Maximum 49000
    $pin = '{0:d6}' -f (Get-Random -Maximum 1000000)
    $streamHost = Start-Process "$bin\planck-host.exe" -PassThru -NoNewWindow -RedirectStandardOutput "$work\host.log" -RedirectStandardError "$work\host.err" -ArgumentList (
        "-synth -width 1280 -height 720 -fps 60 -codec $Codec -listen 127.0.0.1:$port -media-port $($port + 1) -discovery-port 0 " +
        "-no-audio -no-input -no-tailscale -mic-device off -no-telemetry -clipboard off -vdd off -pin $pin -config `"$work\host`"")
    $end = (Get-Date).AddSeconds(20)
    while (-not (Test-Path "$work\host\host.ready") -and -not $streamHost.HasExited -and (Get-Date) -lt $end) { Start-Sleep -Milliseconds 100 }
    if (-not (Test-Path "$work\host\host.ready")) {
        if (-not $streamHost.HasExited) { $streamHost.Kill(); $streamHost.WaitForExit() }
        foreach ($f in 'host.log', 'host.err') { "$(Get-Content "$work\$f" -Raw)".Replace($pin, '<pin>') | Write-Output }
        throw 'FAILED: planck-host did not reach host.ready'
    }
    $code = Run "$bin\planck-client.exe" "-headless -no-tailscale -clipboard off -json -connect 127.0.0.1:$port -pin $pin -codec $Codec -no-audio -duration 5s -config `"$work\client`"" 40 "$work\client.json"
    $json = "$(Get-Content "$work\client.json" -Raw)"
    if ($code -ne 0 -or -not $json) {
        if (-not $streamHost.HasExited) { $streamHost.Kill(); $streamHost.WaitForExit() }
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
