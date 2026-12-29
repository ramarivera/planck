# Installs, supervises, upgrades, rolls back and removes the Blood Planck Host
# service on a real Windows machine, under names of its own
# (blood/cmd/planck_service_setup/selftest.blood). It needs an elevated shell.
# It never touches an installed Planck, shows no window, captures nothing, and
# removes exactly what it created.
#
#   powershell -ExecutionPolicy Bypass -File scripts\test-windows-service-blood.ps1 -HostDir <folder> -SelfTest <exe>
#
# -HostDir holds planck-host.exe and the DLLs it needs; -SelfTest is
# `blood build planck.service_setup.selftest.main`.
param(
    [Parameter(Mandatory)][string]$HostDir,
    [Parameter(Mandatory)][string]$SelfTest
)
$ErrorActionPreference = 'Stop'
$name = 'PlanckHostSelfTest'
$task = 'Planck Host Self Test'
$dir = Join-Path $env:ProgramFiles 'PlanckSelfTest'
$data = Join-Path $env:ProgramData 'PlanckSelfTest'
$config = Join-Path $data 'host'
$key = 'HKLM:\SOFTWARE\PlanckSelfTest'
$exe = Join-Path $dir 'planck-host.exe'
$marker = Join-Path $config 'host.ready'

function Get-Leftovers {
    if (Get-Service $name -ErrorAction SilentlyContinue) { "service $name" }
    if (Get-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue) { "task $task" }
    foreach ($p in $dir, $data, $key) { if (Test-Path -LiteralPath $p) { $p } }
}
function Check([bool]$ok, [string]$what) {
    if (-not $ok) { throw "FAILED: $what" }
    Write-Output "ok: $what"
}
function Setup([string]$action, [int]$want = 0) {
    # Start-Process -Wait would also wait for the task's children.
    $p = Start-Process $SelfTest -ArgumentList "`"$exe`" $action" -PassThru -NoNewWindow -RedirectStandardError (Join-Path $env:TEMP "$name.err")
    $null = $p.Handle
    if (-not $p.WaitForExit(90000)) { $p.Kill(); throw "$action timed out" }
    $text = "$(Get-Content (Join-Path $env:TEMP "$name.err") -Raw)".Trim()
    if ($p.ExitCode -ne $want) { throw "$action exited with $($p.ExitCode), want ${want}: $text" }
    return $text
}
function Get-Worker {
    $id = 0
    if ([int]::TryParse("$(Get-Content -LiteralPath $marker -Raw -ErrorAction SilentlyContinue)".Trim(), [ref]$id)) {
        Get-CimInstance Win32_Process -Filter "ProcessId=$id"
    }
}
function Wait-Until([scriptblock]$cond, [int]$seconds, [string]$what) {
    $end = (Get-Date).AddSeconds($seconds)
    while (-not (& $cond)) {
        if ((Get-Date) -gt $end) { throw "FAILED: $what" }
        Start-Sleep -Milliseconds 200
    }
    Write-Output "ok: $what"
}

$found = @(Get-Leftovers)
if ($found) { throw "Not clean, so nothing was started: $($found -join ', ')" }
if (-not ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'This test needs an elevated shell.'
}
$failure = $null
$hadSystem = Test-Path -LiteralPath (Join-Path $env:SystemRoot 'System32\config\systemprofile\AppData\Roaming\planck')
try {
    New-Item -ItemType Directory $dir | Out-Null
    Copy-Item -Path (Join-Path $HostDir '*') -Destination $dir -Recurse
    # The task an older install ran its host from, as test-windows-installers.ps1 makes it.
    $cmd = Join-Path $dir 'run-host.cmd'
    Set-Content -LiteralPath $cmd '@exit /b 0' -Encoding ascii
    $action = New-ScheduledTaskAction -Execute 'conhost.exe' -Argument "--headless cmd.exe /d /c `"$cmd`"" -WorkingDirectory $dir
    Register-ScheduledTask -TaskName $task -Action $action -User 'SYSTEM' | Out-Null

    # Through cmd: Windows PowerShell makes an error of a native program's stderr.
    cmd.exe /d /c "`"$exe`" service 2>nul"
    Check ($LASTEXITCODE -eq 2) 'planck-host service refuses to run from a shell'

    # A made-up identity, whose key path must follow it to the new folder.
    $from = Join-Path $dir 'profile'
    $to = Join-Path $data 'migrated'
    New-Item -ItemType Directory $from, $data | Out-Null
    [IO.File]::WriteAllText((Join-Path $from 'host.json'), (@{ name = 'Test'; keyPath = (Join-Path $from 'id\key.pem').ToUpper() } | ConvertTo-Json))
    New-Item -ItemType Directory (Join-Path $from 'id') | Out-Null
    Set-Content -LiteralPath (Join-Path $from 'id\key.pem') 'not a key'
    & $exe migrate-config -from $from -to $to | Out-Null
    $moved = Get-Content -LiteralPath (Join-Path $to 'host.json') -Raw | ConvertFrom-Json
    Check ($LASTEXITCODE -eq 0 -and $moved.keyPath -eq (Join-Path $to 'id\key.pem') -and (Test-Path -LiteralPath $moved.keyPath)) 'migrate-config moves the identity and its paths'
    Check ((Get-Acl $to).AreAccessRulesProtected) 'migrate-config locks the new folder'
    # Setup only accepts a folder that the system or an administrator owns.
    Remove-Item -LiteralPath $data -Recurse -Force

    Setup 'prepare' | Out-Null
    Setup 'install S-1-0-0' | Out-Null
    $svc = Get-CimInstance Win32_Service -Filter "Name='$name'"
    Check ($svc.State -eq 'Running' -and $svc.StartMode -eq 'Auto' -and $svc.StartName -eq 'LocalSystem') 'service runs, starts by itself, as LocalSystem'
    Check ($svc.PathName.StartsWith("`"$exe`" service -config $config -- ")) 'service command line'
    Check (-not (Get-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue)) 'old scheduled task retired'
    $failureActions = (sc.exe qfailure $name) -join "`n"
    Check (([regex]::Matches($failureActions, 'RESTART')).Count -eq 3 -and $failureActions -match '86400') 'restarts after failures'
    $acl = Get-Acl $config
    $ids = $acl.Access | ForEach-Object { $_.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value } | Sort-Object -Unique
    Check ($acl.AreAccessRulesProtected -and ($ids -join ',') -eq 'S-1-5-18,S-1-5-32-544') 'config is open to SYSTEM and Administrators only'

    $worker = Get-Worker
    $owner = Invoke-CimMethod -InputObject $worker -MethodName GetOwnerSid
    $console = (Get-Process -Name explorer -ErrorAction SilentlyContinue | Select-Object -First 1).SessionId
    Check ($worker.ParentProcessId -eq $svc.ProcessId -and $worker.ExecutablePath -eq $exe) 'worker is the service''s child'
    Check ($worker.SessionId -ne 0 -and ($null -eq $console -or $worker.SessionId -eq $console) -and $owner.Sid -eq 'S-1-5-18') "worker runs as SYSTEM in console session $($worker.SessionId)"
    $ports = Get-NetUDPEndpoint -OwningProcess $worker.ProcessId
    Check (($ports.LocalPort -contains 48120) -and -not ($ports | Where-Object LocalAddress -ne '127.0.0.1')) 'worker listens on its loopback ports only'

    Stop-Process -Id $worker.ProcessId -Force
    Wait-Until { $w = Get-Worker; $w -and $w.ProcessId -ne $worker.ProcessId } 15 'a killed worker comes back'

    # What Windows sees when the service fails: gone without reporting a stop.
    $worker = Get-Worker
    Stop-Process -Id (Get-CimInstance Win32_Service -Filter "Name='$name'").ProcessId -Force
    Wait-Until { -not (Get-Process -Id $worker.ProcessId -ErrorAction SilentlyContinue) } 5 'no worker outlives its service'
    Wait-Until { $w = Get-Worker; (Get-Service $name).Status -eq 'Running' -and $w -and $w.ProcessId -ne $worker.ProcessId } 25 'Windows restarts a service that died'

    # LocalSystem's own profile is where the default settings folder would be.
    $system = Join-Path $env:SystemRoot 'System32\config\systemprofile\AppData\Roaming\planck'
    Check ((Test-Path -LiteralPath (Join-Path $config 'host.json')) -and (Test-Path -LiteralPath $system) -eq $hadSystem) 'the host keeps its settings in the service folder only'

    Setup 'commit' | Out-Null
    Setup 'prepare' | Out-Null
    Check ((Get-Service $name).Status -eq 'Stopped') 'prepare stops the service'
    Check (-not (Test-Path -LiteralPath $marker)) 'the worker shut down by itself and cleared host.ready'
    Setup 'rollback' | Out-Null
    Check ((Get-Service $name).Status -eq 'Running') 'rollback starts it again'

    # An upgrade: stop, new files, start.
    Set-Content -LiteralPath (Join-Path $config 'upgrade-test.txt') 'keep'
    Setup 'prepare' | Out-Null
    Copy-Item -LiteralPath (Join-Path $HostDir 'planck-host.exe') -Destination $exe -Force
    Setup 'install S-1-0-0' | Out-Null
    Setup 'commit' | Out-Null
    Check ((Get-Service $name).Status -eq 'Running' -and (Get-Content (Join-Path $config 'upgrade-test.txt')) -eq 'keep') 'an upgrade keeps the config and serves again'

    Stop-Service $name
    Set-Service $name -StartupType Disabled
    Setup 'prepare' | Out-Null
    Setup 'install S-1-0-0' | Out-Null
    Setup 'commit' | Out-Null
    $svc = Get-CimInstance Win32_Service -Filter "Name='$name'"
    Check ($svc.State -eq 'Stopped' -and $svc.StartMode -eq 'Disabled') 'an upgrade leaves a disabled service alone'

    Write-Output '--- service.log'
    Get-Content (Join-Path $config 'logs\service.log')
    $log = Get-Content (Join-Path $config 'logs\planck-host.log') -Raw
    Check ($log -match 'listening' -and $log -match 'shutting down') 'the worker wrote its own log'
    Setup 'remove' | Out-Null
    Check (-not (Get-Service $name -ErrorAction SilentlyContinue)) 'remove deletes the service'
} catch {
    $failure = $_
    Get-Content (Join-Path $config 'logs\service.log') -ErrorAction SilentlyContinue | Select-Object -Last 20
    Get-Content (Join-Path $config 'logs\planck-host.log') -ErrorAction SilentlyContinue | Where-Object { $_ -notmatch 'PIN' } | Select-Object -Last 20
} finally {
    if (Get-Service $name -ErrorAction SilentlyContinue) {
        Stop-Service $name -Force -ErrorAction SilentlyContinue
        sc.exe delete $name | Out-Null
    }
    if (Get-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue) { Unregister-ScheduledTask -TaskName $task -Confirm:$false }
    foreach ($p in $dir, $data, $key) { Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath (Join-Path $env:TEMP "$name.err") -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 500
}
if ($failure) { Write-Output "$failure"; exit 1 }
$found = @(Get-Leftovers)
if ($found) { throw "Left behind: $($found -join ', ')" }
Write-Output 'PASS: nothing left behind'
