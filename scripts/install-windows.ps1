# Build Planck from this checkout and install it, for local development.
#
#   powershell -ExecutionPolicy Bypass -File scripts\install-windows.ps1 [options]
#
# The exes are built into a temporary folder; planck-client.exe is copied into
# -InstallDir, and a running one from there is stopped first. How the host runs
# is -HostMode:
#
#   service  (default; needs an elevated shell) planck-host.exe goes to
#            -ServiceDir and runs as the -ServiceName Windows service. The service
#            starts the host as LocalSystem in the console session, so it can show
#            and answer UAC prompts and the lock screen. Its config is
#            -ServiceConfig, open to SYSTEM and Administrators only; host.json, the
#            identity and the pairings are copied there from %APPDATA%\planck once,
#            never overwriting, and the old folder is left for rollback. Any
#            "Planck Host" Scheduled Task is removed once the service's host serves
#            (it writes -ServiceConfig\host.ready); if it does not within 30 s,
#            the task is started again. Logs: -ServiceConfig\logs.
#   task     planck-host.exe runs from a Scheduled Task (-HostTaskName) as the
#            current user through run-host.cmd, with no elevation. UAC prompts
#            and the lock screen do not stream in this mode.
#   none     leave the host alone (-NoHostTask is the same).
#
#   -InstallDir           default $env:LOCALAPPDATA\Programs\Planck
#   -ServiceDir           default $env:ProgramFiles\Planck
#   -ServiceConfig        default $env:ProgramData\Planck\host
#   -ServiceName          default PlanckHost
#   -NoShortcut           no Start Menu shortcut
#   -HostTaskName         default "Planck Host"
#   -HostArgs             planck-host arguments, default none: the built-in ports 41000-41002
#   -EnableSAS            let services send Ctrl+Alt+Del (sets the SoftwareSASGeneration
#                         policy to 1); off by default, as it changes machine policy
#   -Uninstall            remove the service, the task, the exes and the shortcut; builds nothing
#   -PurgeConfig          with -Uninstall, also delete -ServiceConfig (never %APPDATA%\planck)
#   -LaunchClient         start planck-client.exe afterwards
#   -GoBuild              build the Go reference instead of Blood
#   -RegenerateResources  with -GoBuild, run `go run .\scripts\winres generate` even if the .syso files exist
#   -SignCert, -SignPassword  sign both exes with signtool (a .pfx file and its password)
param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'Programs\Planck'),
    [ValidateSet('service', 'task', 'none')]
    [string]$HostMode = 'service',
    [string]$ServiceDir = (Join-Path $env:ProgramFiles 'Planck'),
    [string]$ServiceConfig = (Join-Path $env:ProgramData 'Planck\host'),
    [string]$ServiceName = 'PlanckHost',
    [switch]$NoShortcut,
    [string]$HostTaskName = 'Planck Host',
    [string]$HostArgs = '',
    [switch]$NoHostTask,
    [switch]$EnableSAS,
    [switch]$Uninstall,
    [switch]$PurgeConfig,
    [switch]$LaunchClient,
    [switch]$RegenerateResources,
    [switch]$GoBuild,
    [string]$SignCert = $env:PLANCK_SIGN_CERT,
    [string]$SignPassword = $env:PLANCK_SIGN_PASSWORD
)
$prebuilt = if (!$GoBuild) { $env:PLANCK_APP_DIR }
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
# Resolve caller-relative inputs before changing to the checkout. The process
# working directory can differ from PowerShell's current location.
function Get-InputPath([string]$path) {
    if ([string]::IsNullOrWhiteSpace($path)) { throw 'Expected a non-empty path' }
    $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($path)
}
$InstallDir = Get-InputPath $InstallDir
$ServiceDir = Get-InputPath $ServiceDir
$ServiceConfig = Get-InputPath $ServiceConfig
if (!$Uninstall -and $prebuilt) { $prebuilt = Get-InputPath $prebuilt }
if (!$Uninstall -and $SignCert) { $SignCert = Get-InputPath $SignCert }
Set-Location -LiteralPath $root

function Invoke-Checked([string]$what, [scriptblock]$block) {
    Write-Host "==> $what"
    & $block
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit $LASTEXITCODE)" }
}

# ConvertTo-NativeArg quotes $arg so the CRT's command-line parser, which
# sc.exe and Go programs use, reads it back as one argument unchanged.
function ConvertTo-NativeArg([string]$arg) {
    if ($arg -and $arg -notmatch '[\s"]') { return $arg }
    $out = '"'
    $slashes = 0
    foreach ($c in $arg.ToCharArray()) {
        if ($c -eq '\') { $slashes++; continue }
        if ($c -eq '"') { $out += ('\' * (2 * $slashes + 1)) + '"' }
        else { $out += ('\' * $slashes) + $c }
        $slashes = 0
    }
    return $out + ('\' * (2 * $slashes)) + '"'
}

# Invoke-Native runs $exe with $argv on a command line built here, not by
# PowerShell, whose native argument passing drops or splits embedded quotes
# differently in Windows PowerShell 5.1 and PowerShell 7. It sets
# $LASTEXITCODE and writes the program's output.
function Invoke-Native([string]$exe, [string[]]$argv) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = ($argv | ForEach-Object { ConvertTo-NativeArg $_ }) -join ' '
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $p = [System.Diagnostics.Process]::Start($psi)
    $stdout = $p.StandardOutput.ReadToEndAsync()
    $stderr = $p.StandardError.ReadToEnd()
    $p.WaitForExit()
    $text = ($stdout.Result + $stderr).Trim()
    if ($text) { Write-Host $text }
    $global:LASTEXITCODE = $p.ExitCode
}

function Get-ProcessesUnder([string]$name, [string[]]$dirs) {
    $prefixes = $dirs | Where-Object { $_ } | ForEach-Object { $_.TrimEnd('\') + '\' }
    Get-CimInstance Win32_Process -Filter "Name='$name'" | Where-Object {
        $exe = $_.ExecutablePath
        $exe -and ($prefixes | Where-Object { $exe.StartsWith($_, [StringComparison]::OrdinalIgnoreCase) })
    }
}

function Stop-ProcessesUnder([string]$name, [string[]]$dirs) {
    $procs = @(Get-ProcessesUnder $name $dirs)
    if ($procs.Count -eq 0) { return }
    Write-Host "==> stopping $name"
    foreach ($p in $procs) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
    $deadline = (Get-Date).AddSeconds(10)
    while ((Get-ProcessesUnder $name $dirs) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 100 }
}

function Test-Elevated {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    ([Security.Principal.WindowsPrincipal]$id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Assert-Elevated([string]$why) {
    if (-not (Test-Elevated)) { throw "$why needs an elevated PowerShell (Run as administrator)." }
}

function Stop-HostTask {
    $task = Get-ScheduledTask -TaskName $HostTaskName -ErrorAction SilentlyContinue
    $dirs = @()
    if ($task) {
        foreach ($a in $task.Actions) {
            if ("$($a.Arguments)" -match '(?i)([A-Za-z]:\\[^"]*?)\\run-host\.cmd') { $dirs += $Matches[1] }
        }
        Write-Host "==> stopping task $HostTaskName"
        schtasks /End /TN $HostTaskName 2>&1 | Out-Null
    }
    return , $dirs
}

function Remove-HostTask {
    if (Get-ScheduledTask -TaskName $HostTaskName -ErrorAction SilentlyContinue) {
        Write-Host "==> removing task $HostTaskName"
        Unregister-ScheduledTask -TaskName $HostTaskName -Confirm:$false
    }
}

function Stop-HostService {
    $svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
    if ($svc -and $svc.Status -ne 'Stopped') {
        Write-Host "==> stopping service $ServiceName"
        Stop-Service -Name $ServiceName -Force
        $svc.WaitForStatus('Stopped', [TimeSpan]::FromSeconds(30))
    }
    return $svc
}

# Wait-HostReady waits until the service runs and its worker has bound its
# listener: planck-host run writes host.ready with its PID once it serves.
# The PID must still be alive a moment later, so a worker that binds and
# then dies does not count. It returns the worker's PID, or 0 on timeout.
function Wait-HostReady([string]$marker, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        $svc = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
        $text = Get-Content -LiteralPath $marker -Raw -ErrorAction SilentlyContinue
        $workerPid = 0
        if ($svc -and $svc.Status -eq 'Running' -and $text -and [int]::TryParse($text.Trim(), [ref]$workerPid) -and
            (Get-Process -Id $workerPid -ErrorAction SilentlyContinue)) {
            Start-Sleep -Seconds 2
            if ((Get-Process -Id $workerPid -ErrorAction SilentlyContinue) -and (Test-Path -LiteralPath $marker) -and
                (Get-Service -Name $ServiceName).Status -eq 'Running') {
                return $workerPid
            }
        }
        Start-Sleep -Milliseconds 250
    }
    return 0
}

function Remove-HostService {
    if (Stop-HostService) {
        Write-Host "==> removing service $ServiceName"
        sc.exe delete $ServiceName | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "sc.exe delete $ServiceName failed (exit $LASTEXITCODE)" }
    }
}

# The licence files of scripts\bundle-blood-windows.ps1, of any version.
$bloodLicense = '^((OpenSSL|ngtcp2|Opus)-\d+(\.\d+)+|Blood|Blood-Unicode|MyGo|Archivo-font|Martian-Mono-font)\.txt$|^Blood-third-party-notices\.md$'
# And its typefaces.
$bloodFont = '^(Archivo-(Regular|Medium|SemiBold|ExpandedSemiBold)|MartianMono-SemiCondensed(Medium)?)\.ttf$|^PlanckIcons\.otf$'
$bloodFiles = @{ licenses = $bloodLicense; fonts = $bloodFont }

# Remove-BloodFiles removes those files and nothing else: -InstallDir can be
# any folder, and its licenses and fonts folders may hold files that are not
# Planck's.
function Remove-BloodFiles {
    foreach ($folder in $bloodFiles.Keys) {
        $dir = Join-Path $InstallDir $folder
        if (-not (Test-Path -LiteralPath $dir -PathType Container)) { continue }
        Get-ChildItem -LiteralPath $dir -File -Force | Where-Object { $_.Name -match $bloodFiles[$folder] } | Remove-Item -Force -ErrorAction SilentlyContinue
        if (-not (Get-ChildItem -LiteralPath $dir -Force)) { Remove-Item -LiteralPath $dir -Force -ErrorAction SilentlyContinue }
    }
}

if ($NoHostTask) { $HostMode = 'none' }
$hasService = [bool](Get-Service -Name $ServiceName -ErrorAction SilentlyContinue)

if ($Uninstall) {
    if ($hasService -or (Test-Path -LiteralPath $ServiceDir)) { Assert-Elevated 'Removing the Planck Host service' }
    Remove-HostService
    $dirs = Stop-HostTask
    Remove-HostTask
    Stop-ProcessesUnder 'planck-host.exe' (@($InstallDir, $ServiceDir) + $dirs)
    Stop-ProcessesUnder 'planck-client.exe' @($InstallDir)
    foreach ($f in @('planck-client.exe', 'planck-host.exe', 'run-host.cmd', 'LICENSE.txt', 'THIRD_PARTY_NOTICES.md')) {
        Remove-Item -LiteralPath (Join-Path $InstallDir $f) -Force -ErrorAction SilentlyContinue
    }
    Remove-BloodFiles
    if (Test-Path -LiteralPath $ServiceDir) {
        foreach ($f in @('planck-host.exe', 'LICENSE.txt')) {
            Remove-Item -LiteralPath (Join-Path $ServiceDir $f) -Force -ErrorAction SilentlyContinue
        }
        if (-not (Get-ChildItem -LiteralPath $ServiceDir -Force)) { Remove-Item -LiteralPath $ServiceDir -Force }
    }
    Remove-Item -LiteralPath (Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Planck.lnk') -Force -ErrorAction SilentlyContinue
    if ($PurgeConfig -and (Test-Path -LiteralPath $ServiceConfig)) {
        Write-Host "==> deleting $ServiceConfig"
        Remove-Item -Recurse -Force -LiteralPath $ServiceConfig
    }
    Write-Host "==> uninstalled; $(Join-Path $env:APPDATA 'planck') is left as it was"
    return
}

if ($HostMode -eq 'service') { Assert-Elevated '-HostMode service' }
if ($HostMode -eq 'task' -and $hasService) {
    Assert-Elevated "Switching to -HostMode task removes the $ServiceName service and"
}
if ($EnableSAS) { Assert-Elevated '-EnableSAS' }
if ($HostMode -eq 'task' -and $InstallDir -match '[%"&|<>^!]') {
    throw "-InstallDir '$InstallDir' contains a cmd.exe metacharacter. Choose another path for -HostMode task."
}
if (!$NoShortcut -and $InstallDir -match '%') {
    throw "-InstallDir '$InstallDir' contains %. Shortcut targets expand environment variables. Choose another path or pass -NoShortcut."
}

if ($prebuilt) {
    if (-not (Test-Path -LiteralPath $prebuilt -PathType Container)) {
        throw "PLANCK_APP_DIR '$prebuilt' does not exist"
    }
    $prebuilt = (Resolve-Path -LiteralPath $prebuilt).ProviderPath
    if ($prebuilt.TrimEnd('\', '/') -ieq $InstallDir.TrimEnd('\', '/')) {
        throw "PLANCK_APP_DIR and -InstallDir cannot be the same folder ($InstallDir)"
    }
}

$version = $null
if (Test-Path -LiteralPath 'internal\version\version.go' -PathType Leaf) {
    $m = Select-String -LiteralPath 'internal\version\version.go' -Pattern '^var Version = "(.+)"$' | Select-Object -First 1
    if ($m) { $version = $m.Matches[0].Groups[1].Value }
}
if (-not $version -and -not $prebuilt) { throw 'no version in internal\version\version.go' }
# Outside a checkout, Windows PowerShell raises what git writes to stderr.
$commit = try { git rev-parse --short=12 HEAD 2>$null } catch { }
if (-not $commit) { $commit = 'unknown' }
$buildDate = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
$pkg = 'github.com/planckdotgg/planck/internal/version'
$ldflags = "-s -w -X $pkg.Commit=$commit -X $pkg.BuildDate=$buildDate"

$env:CGO_ENABLED = '0'
$env:GOOS = 'windows'
$env:GOARCH = 'amd64'

if ($GoBuild) {
    $syso = @('cmd\planck-client\rsrc_windows_amd64.syso', 'cmd\planck-host\rsrc_windows_amd64.syso')
    if ($RegenerateResources -or ($syso | Where-Object { -not (Test-Path $_) })) {
        Invoke-Checked 'icon and version resources' { go run .\scripts\winres generate }
    }
}

$signtool = $null
if ($SignCert) {
    if (-not (Test-Path -LiteralPath $SignCert)) { throw "the signing certificate $SignCert does not exist" }
    $signtool = (Get-Command signtool.exe -ErrorAction SilentlyContinue).Source
    if (-not $signtool) {
        $signtool = (Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue | Sort-Object FullName | Select-Object -Last 1).FullName
    }
    if (-not $signtool) { throw 'a signing certificate was given, but signtool.exe was not found' }
}

$stage = Join-Path ([System.IO.Path]::GetTempPath()) ("planck-install-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $stage | Out-Null
try {
    if (-not $GoBuild -and -not $prebuilt) {
        # The install signs both programs below. Don't sign the staging zip too.
        $savedDist = $env:PLANCK_DIST_DIR
        try {
            $env:PLANCK_DIST_DIR = Join-Path $stage 'blood'
            & (Join-Path $PSScriptRoot 'bundle-blood-windows.ps1') -SignCert '' -SignPassword ''
            $prebuilt = Join-Path $env:PLANCK_DIST_DIR 'windows-x64\Planck'
        } finally {
            $env:PLANCK_DIST_DIR = $savedDist
        }
    }
    $client = Join-Path $stage 'planck-client.exe'
    $hostExe = Join-Path $stage 'planck-host.exe'
    if ($prebuilt) {
        foreach ($folder in $bloodFiles.Keys) {
            $files = @(Get-ChildItem -LiteralPath (Join-Path $prebuilt $folder))
            $unknown = $files | Where-Object { $_.PSIsContainer -or $_.Name -notmatch $bloodFiles[$folder] }
            if ($unknown) { throw "$folder\$($unknown.Name -join ', '): not a file this script knows, so it could not remove it again" }
            # Capture resources before removing the old version. A junction
            # can make two different input paths refer to the same folder.
            $resourceDir = Join-Path $stage $folder
            New-Item -ItemType Directory $resourceDir | Out-Null
            foreach ($file in $files) {
                Copy-Item -LiteralPath $file.FullName -Destination $resourceDir
            }
        }
        foreach ($required in 'licenses\Blood.txt', 'fonts\PlanckIcons.otf') {
            $resource = Join-Path $stage $required
            if (-not (Test-Path -LiteralPath $resource -PathType Leaf) -or (Get-Item -LiteralPath $resource).Length -eq 0) {
                throw "Incomplete Blood bundle at $prebuilt (missing $required)"
            }
        }
        Copy-Item -LiteralPath (Join-Path $prebuilt 'planck-client.exe') -Destination $client
        Copy-Item -LiteralPath (Join-Path $prebuilt 'planck-host.exe') -Destination $hostExe
        $prebuiltVersion = (Get-Item -LiteralPath $client).VersionInfo.ProductVersion
        if ($prebuiltVersion) { $version = $prebuiltVersion }
    } else {
        Invoke-Checked "planck-client $version" { go build -trimpath -tags mygo_noinspector "-ldflags=$ldflags -H=windowsgui" -o $client .\cmd\planck-client }
        Invoke-Checked "planck-host $version" { go build -trimpath "-ldflags=$ldflags" -o $hostExe .\cmd\planck-host }
        Invoke-Checked 'check planck-client resources' { go run .\scripts\winres check -version $version $client }
        Invoke-Checked 'check planck-host resources' { go run .\scripts\winres check -version $version $hostExe }
    }
    if ($signtool) {
        foreach ($f in @($client, $hostExe)) {
            Invoke-Checked "sign $(Split-Path -Leaf $f)" {
                & $signtool sign /f $SignCert /p $SignPassword /fd sha256 /tr http://timestamp.digicert.com /td sha256 $f
            }
        }
    }

    $licenseSrc = if ($prebuilt -and (Test-Path -LiteralPath (Join-Path $prebuilt 'LICENSE.txt') -PathType Leaf)) { Join-Path $prebuilt 'LICENSE.txt' } else { 'LICENSE' }
    $noticesSrc = if ($prebuilt -and (Test-Path -LiteralPath (Join-Path $prebuilt 'THIRD_PARTY_NOTICES.md') -PathType Leaf)) { Join-Path $prebuilt 'THIRD_PARTY_NOTICES.md' } else { 'THIRD_PARTY_NOTICES.md' }
    $licenseStaged = Join-Path $stage 'LICENSE.txt'
    $noticesStaged = Join-Path $stage 'THIRD_PARTY_NOTICES.md'
    Copy-Item -LiteralPath $licenseSrc -Destination $licenseStaged -Force
    Copy-Item -LiteralPath $noticesSrc -Destination $noticesStaged -Force

    New-Item -ItemType Directory -Force $InstallDir | Out-Null
    Stop-ProcessesUnder 'planck-client.exe' @($InstallDir)

    if ($HostMode -ne 'none') {
        $searchDirs = @($InstallDir, $ServiceDir) + (Stop-HostTask)
        Stop-HostService | Out-Null
        Stop-ProcessesUnder 'planck-host.exe' $searchDirs
    }

    Write-Host "==> install $InstallDir"
    Copy-Item -LiteralPath $client -Destination $InstallDir -Force
    if ($HostMode -ne 'service') { Copy-Item -LiteralPath $hostExe -Destination $InstallDir -Force }
    Copy-Item -LiteralPath $licenseStaged -Destination (Join-Path $InstallDir 'LICENSE.txt') -Force
    Copy-Item -LiteralPath $noticesStaged -Destination (Join-Path $InstallDir 'THIRD_PARTY_NOTICES.md') -Force
    # Go's programs come without these; do not leave a Blood build's behind.
    Remove-BloodFiles
    if ($prebuilt) {
        foreach ($folder in $bloodFiles.Keys) {
            $dstFolder = Join-Path $InstallDir $folder
            New-Item -ItemType Directory -Force $dstFolder | Out-Null
            Get-ChildItem -LiteralPath (Join-Path $stage $folder) | ForEach-Object {
                Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $dstFolder $_.Name) -Force
            }
        }
    }

    if ($HostMode -eq 'service') {
        # The legacy task and its files stay until the service's worker
        # serves, so a failed migration, service start or host start can
        # bring the task back.
        $readyMarker = Join-Path $ServiceConfig 'host.ready'
        $readySeconds = 30
        $hadTask = [bool](Get-ScheduledTask -TaskName $HostTaskName -ErrorAction SilentlyContinue)
        $hadService = [bool](Get-Service -Name $ServiceName -ErrorAction SilentlyContinue)
        try {
            Write-Host "==> install $ServiceDir"
            New-Item -ItemType Directory -Force $ServiceDir | Out-Null
            $svcExe = Join-Path $ServiceDir 'planck-host.exe'
            Copy-Item -LiteralPath $hostExe -Destination $svcExe -Force
            Copy-Item -LiteralPath $licenseStaged -Destination (Join-Path $ServiceDir 'LICENSE.txt') -Force
            Invoke-Checked "move the host's config to $ServiceConfig" {
                Invoke-Native $svcExe @('migrate-config', '-from', (Join-Path $env:APPDATA 'planck'), '-to', $ServiceConfig)
            }
            $bin = "$(ConvertTo-NativeArg $svcExe) service -config $(ConvertTo-NativeArg $ServiceConfig)"
            if ($HostArgs) { $bin += " -- $HostArgs" }
            if ($hadService) {
                Invoke-Checked "configure service $ServiceName" {
                    Invoke-Native 'sc.exe' @('config', $ServiceName, 'binPath=', $bin, 'start=', 'auto', 'obj=', 'LocalSystem')
                }
            } else {
                Write-Host "==> service $ServiceName"
                New-Service -Name $ServiceName -BinaryPathName $bin -DisplayName 'Planck Host' -StartupType Automatic `
                    -Description 'Streams this PC to Planck clients, including UAC prompts and the lock screen.' | Out-Null
            }
            $got = (Get-CimInstance Win32_Service -Filter "Name='$ServiceName'").PathName
            if ($got -ne $bin) { throw "service $ServiceName has the command line [$got], want [$bin]" }
            Invoke-Checked "restart $ServiceName on failure" {
                Invoke-Native 'sc.exe' @('failure', $ServiceName, 'reset=', '86400', 'actions=', 'restart/5000/restart/5000/restart/30000')
            }
            Remove-Item -LiteralPath $readyMarker -Force -ErrorAction SilentlyContinue
            if (Test-Path -LiteralPath $readyMarker) { throw "could not remove the stale $readyMarker" }
            Write-Host "==> start service $ServiceName"
            Start-Service -Name $ServiceName
            (Get-Service -Name $ServiceName).WaitForStatus('Running', [TimeSpan]::FromSeconds(30))
            Write-Host "==> wait up to $readySeconds s for the host to serve"
            $workerPid = Wait-HostReady $readyMarker $readySeconds
            if (-not $workerPid) {
                throw "service $ServiceName runs, but its host did not start serving within $readySeconds s; see $(Join-Path $ServiceConfig 'logs')"
            }
            Write-Host "==> host serving (pid $workerPid)"
        } catch {
            if ($hadTask) {
                Write-Host "==> the service's host did not start; going back to task $HostTaskName"
                try {
                    if ($hadService) { Stop-HostService | Out-Null } else { Remove-HostService }
                } catch { Write-Warning "could not stop service ${ServiceName}: $_" }
                Stop-ProcessesUnder 'planck-host.exe' @($ServiceDir)
                schtasks /Run /TN $HostTaskName 2>&1 | Out-Null
            }
            throw
        }
        Remove-HostTask
        if ($InstallDir.TrimEnd('\', '/') -ine $ServiceDir.TrimEnd('\', '/')) {
            Remove-Item -LiteralPath (Join-Path $InstallDir 'planck-host.exe') -Force -ErrorAction SilentlyContinue
        }
        Remove-Item -LiteralPath (Join-Path $InstallDir 'run-host.cmd') -Force -ErrorAction SilentlyContinue
    }

    if ($HostMode -eq 'task') {
        Remove-HostService
        $cmdPath = Join-Path $InstallDir 'run-host.cmd'
        $lines = @(
            '@echo off',
            'cd /d "%~dp0"',
            "`"%~dp0planck-host.exe`" $HostArgs > `"%~dp0planck-host.out.log`" 2> `"%~dp0planck-host.err.log`""
        )
        [System.IO.File]::WriteAllText($cmdPath, (($lines -join "`r`n") + "`r`n"), [System.Text.Encoding]::ASCII)
        $action = New-ScheduledTaskAction -Execute 'conhost.exe' -Argument "--headless cmd.exe /d /c `"$cmdPath`"" -WorkingDirectory $InstallDir
        $user = "$env:USERDOMAIN\$env:USERNAME"
        $principal = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Limited
        $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew
        Write-Host "==> task $HostTaskName"
        Register-ScheduledTask -TaskName $HostTaskName -Action $action -Principal $principal -Settings $settings -Force | Out-Null
    }

    if (-not $NoShortcut) {
        $lnk = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Planck.lnk'
        $shell = New-Object -ComObject WScript.Shell
        $sc = $shell.CreateShortcut($lnk)
        $sc.TargetPath = Join-Path $InstallDir 'planck-client.exe'
        $sc.WorkingDirectory = $InstallDir
        $sc.IconLocation = "$(Join-Path $InstallDir 'planck-client.exe'),0"
        $sc.Save()
        Write-Host "==> shortcut $lnk"
    }

    if ($EnableSAS) {
        Write-Host '==> SoftwareSASGeneration = 1 (services may send Ctrl+Alt+Del)'
        Set-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System' -Name SoftwareSASGeneration -Type DWord -Value 1
    }
    if ($HostMode -eq 'task') {
        Invoke-Checked "start task $HostTaskName" { schtasks /Run /TN $HostTaskName }
    }
    if ($LaunchClient) {
        Write-Host '==> launching planck-client'
        Start-Process (Join-Path $InstallDir 'planck-client.exe') -WorkingDirectory $InstallDir
    }
    Write-Host "==> installed $version to $InstallDir"
} finally {
    Remove-Item -Recurse -Force -LiteralPath $stage -ErrorAction SilentlyContinue
}
