# Shared by the Blood release scripts for Windows; dot-source it.

# Takes over the environment of Visual Studio's x64 C++ tools, unless this
# shell already has it.
function Import-VisualStudio {
    if ($env:VSCMD_ARG_TGT_ARCH -eq 'x64' -and (Get-Command cl.exe -ErrorAction SilentlyContinue)) { return }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw 'Visual Studio with the C++ tools was not found' }
    $vs = & $vswhere -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio has no x64 C++ tools' }
    # vcvars64 expands PATH in cmd.exe, where a line can be at most 8191
    # characters. Keep the caller's tools (including mise's) out of that
    # expansion and put them back after the Visual Studio tools.
    $callerPath = $env:Path
    try {
        $env:Path = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"
        $vars = cmd.exe /d /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set"
        if ($LASTEXITCODE) { throw "vcvars64.bat in $vs failed (exit $LASTEXITCODE)" }
    } finally {
        $env:Path = $callerPath
    }
    foreach ($line in $vars) {
        if ($line -match '^Path=(.*)$') { $env:Path = "$($matches[1]);$callerPath"; continue }
        if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process') }
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw "vcvars64.bat in $vs did not work" }
}

# Resolves a complete Blood toolchain (exe + root containing share\blood and
# licence files) for WorkspaceRoot. Blood's Windows user installer places a
# copy of blood.exe in ~\.blood\bin without share\blood or licences while
# keeping the complete versioned toolchain in ~\.blood\v<version>\; when PATH
# hits that copy first (or omits Blood), resolve the pinned complete toolchain.
function Resolve-BloodToolchain([string]$WorkspaceRoot) {
    $pinned = $null
    if ($WorkspaceRoot) {
        $ws = Join-Path $WorkspaceRoot 'workspace.blood'
        if (Test-Path -LiteralPath $ws -PathType Leaf) {
            $match = Select-String -LiteralPath $ws -Pattern '^\s*toolchain:\s*"([^"]+)"' | Select-Object -First 1
            if ($match) { $pinned = $match.Matches[0].Groups[1].Value }
        }
    }

    function Test-BloodCandidate([string]$exePath) {
        if (-not $exePath -or -not (Test-Path -LiteralPath $exePath -PathType Leaf)) { return $null }
        $item = Get-Item -LiteralPath $exePath -ErrorAction SilentlyContinue
        if (-not $item) { return $null }
        $resolved = $item.FullName
        if ($item.LinkType -eq 'SymbolicLink' -and $item.Target) {
            $target = @($item.Target)[0]
            if (-not [IO.Path]::IsPathRooted($target)) {
                $target = Join-Path (Split-Path -Parent $resolved) $target
            }
            if (Test-Path -LiteralPath $target -PathType Leaf) {
                $resolved = [IO.Path]::GetFullPath($target)
            }
        }
        $binDir = Split-Path -Parent $resolved
        $roots = @($binDir)
        $parent = Split-Path -Parent $binDir
        if ($parent) { $roots += $parent }
        foreach ($candidateRoot in $roots) {
            if ((Test-Path -LiteralPath (Join-Path $candidateRoot 'share\blood') -PathType Container) -and
                (Test-Path -LiteralPath (Join-Path $candidateRoot 'LICENSE') -PathType Leaf) -and
                (Test-Path -LiteralPath (Join-Path $candidateRoot 'THIRD-PARTY-NOTICES.md') -PathType Leaf) -and
                (Test-Path -LiteralPath (Join-Path $candidateRoot 'UNICODE-LICENSE.txt') -PathType Leaf)) {
                return [pscustomobject]@{
                    Exe  = $resolved
                    Root = $candidateRoot
                }
            }
        }
        return $null
    }

    function Find-VersionedBloodUnder([string]$baseDir, [string]$ver) {
        if (-not $baseDir -or -not $ver -or -not (Test-Path -LiteralPath $baseDir -PathType Container)) { return $null }
        foreach ($rel in @("v$ver\bin\blood.exe", "$ver\bin\blood.exe", "v$ver\blood.exe", "$ver\blood.exe")) {
            $found = Test-BloodCandidate (Join-Path $baseDir $rel)
            if ($found) { return $found }
        }
        return $null
    }

    $incomplete = @()
    foreach ($cmd in @(Get-Command blood.exe -All -ErrorAction SilentlyContinue)) {
        $src = $cmd.Source
        if (-not $src) { continue }
        $found = Test-BloodCandidate $src
        if ($found) { return $found }
        $incomplete += $src
        # e.g. ~\.blood\bin\blood.exe -> check sibling ~\.blood\v<pinned>\bin\blood.exe.
        $dir = Split-Path -Parent $src
        $parent = if ($dir) { Split-Path -Parent $dir } else { $null }
        if ($pinned) {
            foreach ($base in @($parent, $dir)) {
                $found = Find-VersionedBloodUnder $base $pinned
                if ($found) { return $found }
            }
        }
    }

    # Fall back to standard per-user Blood install locations on Windows.
    if ($env:USERPROFILE -and $pinned) {
        $found = Find-VersionedBloodUnder (Join-Path $env:USERPROFILE '.blood') $pinned
        if ($found) { return $found }
    }
    if ($env:LOCALAPPDATA) {
        $found = Test-BloodCandidate (Join-Path $env:LOCALAPPDATA 'Programs\Blood\bin\blood.exe')
        if ($found) { return $found }
    }

    # If a shim was on PATH and the pinned version was not found, check the
    # version that the shim itself reports beside it.
    foreach ($src in $incomplete) {
        $dir = Split-Path -Parent $src
        $parent = if ($dir) { Split-Path -Parent $dir } else { $null }
        $verOut = try { (& $src --version 2>$null) -join ' ' } catch { '' }
        if ($verOut -match '\bblood\s+v?([0-9]+\.[0-9]+\.[0-9]+[^\s)]*)') {
            $shimVer = $Matches[1]
            foreach ($base in @($parent, $dir)) {
                $found = Find-VersionedBloodUnder $base $shimVer
                if ($found) { return $found }
            }
        }
    }

    $verNote = if ($pinned) { "Blood $pinned" } else { 'Blood' }
    if ($incomplete.Count -gt 0) {
        $hint = if ($pinned) { "install $verNote into ~\.blood\v$pinned or " } else { '' }
        throw "found incomplete blood.exe at $($incomplete -join ', ') (missing share\blood or licence files); ${hint}put a complete toolchain's bin folder on PATH"
    }
    $installHint = if ($pinned) { " or in ~\.blood\v$pinned" } else { '' }
    throw "$verNote was not found on PATH$installHint; workspace.blood names the version"
}
