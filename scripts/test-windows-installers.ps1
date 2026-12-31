# Installs and removes the release packages on a disposable GitHub runner only.
# -Dist dist\blood -WixArgs '-d','LicensesDir=licenses' tests the Blood build's.
param([string]$Dist = 'dist', [string[]]$WixArgs = @())
$ErrorActionPreference = 'Stop'
$dir = Join-Path $env:ProgramFiles 'Planck'
$config = Join-Path $env:ProgramData 'Planck\host'
if ((Get-ScheduledTask -TaskName 'Planck Host' -ErrorAction SilentlyContinue) -or
    $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or (Test-Path $dir) -or
    (Test-Path $config) -or (Get-Service PlanckHost -ErrorAction SilentlyContinue)) {
    throw 'Installer tests require a clean hosted runner.'
}

function Run-Installer($file, $arguments) {
    Write-Host "==> $file $arguments"
    $p = Start-Process $file -ArgumentList $arguments -PassThru
    $null = $p.Handle
    if (-not $p.WaitForExit(120000)) { throw "$file timed out" }
    if ($p.ExitCode -ne 0) { throw "$file $arguments failed: $($p.ExitCode)" }
}
function Uninstall-Inno {
    Run-Installer "$dir\unins000.exe" $silent
    # Inno Setup's unins000.exe hands self-deletion to a temp second-phase
    # process and exits before unins000.exe and $dir are gone. Wait for that
    # cleanup so the next install does not race with it or create unins001.exe.
    $innoKey = 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{BECD0868-50DC-4CC9-8F60-630048643082}_is1'
    $deadline = (Get-Date).AddSeconds(30)
    while ((Test-Path -LiteralPath $innoKey) -or (Test-Path -LiteralPath $dir)) {
        if ((Get-Date) -ge $deadline) {
            $left = if (Test-Path -LiteralPath $dir) { (Get-ChildItem -LiteralPath $dir -Force | Select-Object -ExpandProperty Name) -join ', ' } else { '<absent>' }
            throw "Inno Setup uninstall did not finish cleaning up (reg=$(Test-Path -LiteralPath $innoKey), dir=$left)"
        }
        Start-Sleep -Milliseconds 100
    }
}
function Assert-HostService([bool]$expected) {
    $service = Get-CimInstance Win32_Service -Filter "Name='PlanckHost'"
    if (-not $expected) {
        if ($service) { throw 'Unexpected PlanckHost service' }
        return
    }
    if ($service.State -ne 'Running' -or $service.StartMode -ne 'Auto' -or
        $service.StartName -ne 'LocalSystem' -or -not $service.PathName.Contains($config)) {
        throw "Incorrect PlanckHost configuration: $service"
    }
    $acl = Get-Acl $config
    $ids = $acl.Access | ForEach-Object { $_.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value }
    if (-not $acl.AreAccessRulesProtected -or ($ids | Sort-Object) -join ',' -ne 'S-1-5-18,S-1-5-32-544') {
        throw "Unexpected service ACL: $ids"
    }
}

function Set-StoppedHost {
    Stop-Service PlanckHost
    Set-Service PlanckHost -StartupType Disabled
    $svc = Get-CimInstance Win32_Service -Filter "Name='PlanckHost'"
    $path = $svc.PathName + ' -- -port 48120'
    $result = Invoke-CimMethod -InputObject $svc -MethodName Change -Arguments @{PathName=$path}
    if ($result.ReturnValue) { throw 'Could not set custom service arguments' }
    return $path
}
function Assert-StoppedHost($path) {
    $svc = Get-CimInstance Win32_Service -Filter "Name='PlanckHost'"
    if ($svc.State -ne 'Stopped' -or $svc.StartMode -ne 'Disabled' -or $svc.PathName -ne $path) {
        throw 'Setup reset service arguments or enabled a disabled service'
    }
}

$setup = (Get-Item "$Dist\*-windows-x64-setup.exe").FullName
$msi = (Get-Item "$Dist\*-windows-x64.msi").FullName
$silent = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART'
# Match the old conhost task, including the idle /End case.
$legacy = New-Item -ItemType Directory -Path (Join-Path $env:RUNNER_TEMP 'Planck legacy')
$cmd = Join-Path $legacy.FullName 'run-host.cmd'
Set-Content $cmd '@exit /b 0' -Encoding ascii
$action = New-ScheduledTaskAction -Execute 'conhost.exe' -Argument "--headless cmd.exe /d /c `"$cmd`"" -WorkingDirectory $legacy.FullName
Register-ScheduledTask -TaskName 'Planck Host' -Action $action -User 'SYSTEM' | Out-Null
Run-Installer $setup "$silent /ALLUSERS"
Assert-HostService $true
if (Get-ScheduledTask -TaskName 'Planck Host' -ErrorAction SilentlyContinue) { throw 'Legacy task not retired' }
$sentinel = Join-Path $config 'upgrade-test.txt'
Set-Content $sentinel 'keep'
Run-Installer $setup "$silent /ALLUSERS"
Assert-HostService $true
# Simulate cancellation between PrepareToInstall and file replacement.
Run-Installer "$dir\service-setup.exe" 'prepare'
if ((Get-Service PlanckHost).Status -ne 'Stopped') { throw 'Prepare did not stop service' }
Run-Installer "$dir\service-setup.exe" 'rollback'
Assert-HostService $true
$path = Set-StoppedHost
Run-Installer $setup "$silent /ALLUSERS"
Assert-StoppedHost $path
Run-Installer $setup "$silent /ALLUSERS /MERGETASKS=!service"
Assert-HostService $false
Uninstall-Inno
Run-Installer $setup "$silent /ALLUSERS /MERGETASKS=service"
Assert-HostService $true
Uninstall-Inno
Assert-HostService $false
Run-Installer msiexec.exe "/i `"$msi`" /qn /norestart ADDLOCAL=App"
Assert-HostService $false
Run-Installer msiexec.exe "/x `"$msi`" /qn /norestart"
# Exercise major upgrade sequencing with a separate product code.
$old = Join-Path $env:RUNNER_TEMP 'planck-previous.msi'
$app = (Get-Item "$Dist\windows-x64\Planck").FullName
wix build -arch x64 -pdbtype none -d AppVersionNumeric=0.0.1 -d "SourceDir=$app" @WixArgs -o $old packaging\windows\Planck.wxs
if ($LASTEXITCODE) { throw 'Could not build previous MSI fixture' }
Run-Installer msiexec.exe "/i `"$old`" /qn /norestart"
Assert-HostService $true
$path = Set-StoppedHost
Run-Installer msiexec.exe "/i `"$msi`" /qn /norestart"
Assert-StoppedHost $path
Run-Installer msiexec.exe "/fa `"$msi`" /qn /norestart"
Assert-StoppedHost $path
Run-Installer msiexec.exe "/x `"$msi`" /qn /norestart"
Assert-HostService $false
if ((Get-Content $sentinel) -ne 'keep') { throw 'Lost host state' }
