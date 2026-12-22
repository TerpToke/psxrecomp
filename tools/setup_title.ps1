<#
  setup_title.ps1 - build any psxrecomp title on Windows from your own disc.

  A new title, run from a clone of the framework you want it to use:
      powershell -ExecutionPolicy Bypass -File tools\setup_title.ps1 -Project C:\RecompDev\my-title -Disc "C:\Discs\Game\Game.cue"

  An existing title, run from its own folder (disc and BIOS are remembered):
      powershell -ExecutionPolicy Bypass -File psxrecomp\tools\setup_title.ps1
      powershell -ExecutionPolicy Bypass -File psxrecomp\tools\setup_title.ps1 -Package -Channel public

  What it does, in order (finished stages are skipped, so re-running is safe):
    0. Finds the project and the disc
    1. Finds Python 3.11+ (offers to install it with winget if missing)
    2. Finds Git (offers to install it with winget if missing)
    3. Finds the cmake-clang toolchain (offers to download it if missing)
    4. Puts the toolchain first on PATH for this run and prints every tool version
    5. New title only: creates it with title.py add, on this clone's repo and branch
    6. Release builds: finds your own SCPH-1001 v2.2 BIOS dump (by exact SHA-256) or,
       if you have none, offers an OpenBIOS-only test build instead
    7. Builds it with title.py build
    8. Shows the finished .exe and offers to launch it
    9. Offers to save the project in git (local commit only; never pushes)
   10. With -Package: builds a player package with package_title_release.py,
       extracts it into a brand-new folder and offers to launch it like a new player

  Nothing is downloaded or installed without a y/N question first. Nothing about
  the title is written here: its name and .exe come from title.toml. Paths on this
  PC are kept in <RecompRoot>\setup.json, outside every repository. Output is also
  logged to <RecompRoot>\logs\.
#>
param(
    [string]$Project,            # title folder; default: the title this copy of psxrecomp belongs to
    [string]$Disc,               # original .cue; remembered per project
    [string]$Bios,               # your own SCPH-1001 v2.2 dump; remembered for every project
    [string]$RecompRoot = 'C:\RecompDev',
    [ValidateSet('release', 'quick', 'debug')][string]$Mode = 'release',
    [string]$Source,             # new title: account URL holding psxrecomp and recomp-ui (default: this clone's)
    [string]$Branch,             # new title: branch of both to track (default: this clone's)
    [switch]$NoRetailBios,       # skip the BIOS search and go straight to the OpenBIOS-only test build
    [switch]$SkipBuild,
    [switch]$Package,            # after building, make a real player package and test it from a fresh folder
    [ValidateSet('playtest', 'public')][string]$Channel = 'playtest'
)
$Scph1001Sha256 = '71af94d1e47a68c11e8fdb9f8368040601514a42a5a399cda48c7d3bff1e99d3'   # pin from psxrecomp bios/SCPH1001.toml

$ErrorActionPreference = 'Continue'
$ProgressPreference    = 'SilentlyContinue'   # makes Invoke-WebRequest far faster on Windows PowerShell
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$env:PYTHONUNBUFFERED  = '1'
$env:PYTHONIOENCODING  = 'utf-8'

$ToolchainUrl = 'https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/latest/download/cmake-clang-v1-windows-x64.zip'
$ToolchainApi = 'https://api.github.com/repos/RetroPortingToolKit/RetroPorting-Toolchains/releases/latest'
$ToolchainZipName = 'cmake-clang-v1-windows-x64.zip'

# ---------------------------------------------------------------- logging
$LogDir = Join-Path $RecompRoot 'logs'
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$Log    = Join-Path $LogDir ('setup-{0}.log' -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
$Latest = Join-Path $LogDir 'setup-latest.log'
$script:W = New-Object System.IO.StreamWriter($Log, $true, (New-Object System.Text.UTF8Encoding($false)))
$script:W.AutoFlush = $true

function Say([string]$Msg, [string]$Color = 'Gray') {
    Write-Host $Msg -ForegroundColor $Color
    $script:W.WriteLine($Msg)
}
function Stage([string]$Name) { Say ''; Say ('=== ' + $Name + ' ===') 'Cyan' }
function Save-Log {
    # The log is still open for writing, so copy it with shared access instead of Copy-Item.
    $script:W.Flush()
    $src = [System.IO.File]::Open($Log, 'Open', 'Read', 'ReadWrite')
    try {
        $dst = [System.IO.File]::Create($Latest)
        try { $src.CopyTo($dst) } finally { $dst.Close() }
    } finally { $src.Close() }
}
function Fail([string]$Msg) {
    Say ''
    Say ('FAILED: ' + $Msg) 'Red'
    Say ('Full log: ' + $Log) 'Yellow'
    Save-Log
    $script:W.Close()
    Read-Host 'Press Enter to close'
    exit 1
}
function Ask([string]$Question) {
    $a = Read-Host ($Question + ' [y/N]')
    $script:W.WriteLine($Question + ' [y/N] -> ' + $a)
    return ($a -match '^(y|yes)$')
}
function Run-Native([string]$Exe, [string[]]$ArgList, [string]$What) {
    Say ('+ ' + $Exe + ' ' + (($ArgList | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' ')) 'DarkGray'
    & $Exe @ArgList 2>&1 | ForEach-Object {
        $line = "$_"
        Write-Host $line
        $script:W.WriteLine($line)
    }
    $code = $LASTEXITCODE
    if ($code -ne 0) { Fail ($What + ' (exit code ' + $code + ')') }
}
function Refresh-Path {
    $m = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $u = [Environment]::GetEnvironmentVariable('Path', 'User')
    $env:Path = $m + ';' + $u
}
function Has([string]$Cmd) { return [bool](Get-Command $Cmd -ErrorAction SilentlyContinue) }

# ---------------------------------------------------------------- settings
# {"bios": "<path>", "discs": {"<project folder>": "<cue>"}}
$SettingsPath = Join-Path $RecompRoot 'setup.json'
$Settings = @{ bios = ''; discs = @{} }
if (Test-Path -LiteralPath $SettingsPath) {
    try {
        $saved = Get-Content -LiteralPath $SettingsPath -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($saved.bios) { $Settings.bios = [string]$saved.bios }
        if ($saved.discs) { foreach ($p in $saved.discs.PSObject.Properties) { $Settings.discs[$p.Name] = [string]$p.Value } }
    } catch { Say ('Could not read ' + $SettingsPath + '; starting it again.') 'Yellow' }
}
function Write-Settings {
    [System.IO.File]::WriteAllText($SettingsPath, ($Settings | ConvertTo-Json -Depth 4), (New-Object System.Text.UTF8Encoding($false)))
}
function Save-Setting([string]$Name, [string]$Value) {
    if ($Settings[$Name] -ne $Value) { $Settings[$Name] = $Value; Write-Settings }
}

Say ('psxrecomp title setup - ' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss')) 'Cyan'
Say ('PowerShell ' + $PSVersionTable.PSVersion + ' on ' + [Environment]::OSVersion.VersionString + ', ' + [Environment]::ProcessorCount + ' logical CPUs')
Say ('Log: ' + $Log)

# ---------------------------------------------------------------- 0. inputs
Stage '0. Project and disc'
$Framework = Split-Path $PSScriptRoot -Parent
if (-not $Project) {
    $owner = Split-Path $Framework -Parent
    if (Test-Path -LiteralPath (Join-Path $owner 'title.toml')) { $Project = $owner }
    else { Fail 'Say which title to build: -Project <folder>. For a new title, add -Disc <path to the .cue>.' }
}
$Project = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Project).TrimEnd('\', '/')
$IsNew = -not (Test-Path -LiteralPath (Join-Path $Project 'title.toml'))
Say ('Project: ' + $Project) 'Green'

if (-not $Disc) { $Disc = $Settings.discs[$Project] }
if (-not $Disc) { $Disc = (Read-Host 'Paste the full path to your original disc .cue').Trim().Trim('"') }
if (-not $Disc) { Fail 'A disc is needed.' }
$Disc = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Disc)
if (-not (Test-Path -LiteralPath $Disc -PathType Leaf)) { Fail ('Disc .cue not found: ' + $Disc) }
if ([IO.Path]::GetExtension($Disc) -ne '.cue') { Fail ('Building needs the .cue, not: ' + $Disc) }
$cue = [IO.File]::ReadAllText($Disc)   # UTF-8, else the system code page
if ($cue.Contains([string][char]0xFFFD)) { $cue = [IO.File]::ReadAllText($Disc, [Text.Encoding]::Default) }
foreach ($m in [regex]::Matches($cue, '(?im)^\s*FILE\s+(?:"([^"]+)"|(\S+))')) {
    $track = $m.Groups[1].Value + $m.Groups[2].Value
    if (-not (Test-Path -LiteralPath (Join-Path (Split-Path $Disc -Parent) $track))) { Fail ('A file the .cue names is missing beside it: ' + $track) }
}
if ($Settings.discs[$Project] -ne $Disc) { $Settings.discs[$Project] = $Disc; Write-Settings }
Say ('Disc: ' + $Disc) 'Green'

# ---------------------------------------------------------------- 1. python
Stage '1. Python 3.11 or newer'
function Find-Python {
    $cands = New-Object System.Collections.ArrayList
    if (Has 'py') { foreach ($v in '3.14', '3.13', '3.12', '3.11') { [void]$cands.Add(@('py', ('-' + $v))) } }
    [void]$cands.Add(@('python'))
    [void]$cands.Add(@('python3'))
    foreach ($c in $cands) {
        $exe = $c[0]
        $rest = @()
        if ($c.Count -gt 1) { $rest = @($c[1..($c.Count - 1)]) }
        if (-not (Has $exe)) { continue }
        $out = & $exe @rest -c 'import sys;print(sys.version_info[:2]>=(3,11));print(sys.executable);print(sys.version.split()[0])' 2>$null
        if ($LASTEXITCODE -eq 0 -and $out -and $out.Count -ge 3 -and $out[0] -eq 'True') {
            return [pscustomobject]@{ Path = $out[1]; Version = $out[2] }
        }
    }
    return $null
}
$py = Find-Python
if (-not $py) {
    Say 'No Python 3.11+ found (an older Anaconda Python does not count).' 'Yellow'
    if (-not (Has 'winget')) { Fail 'winget is not available. Install Python 3.12 from python.org (tick "Add python.exe to PATH"), then re-run this script.' }
    if (Ask 'Install Python 3.12 from the official winget source (Python.Python.3.12)? winget will show its license prompt.') {
        & winget install -e --id Python.Python.3.12 --source winget
        Refresh-Path
        $py = Find-Python
    }
    if (-not $py) { Fail 'Python 3.11+ is still not available. If it just installed, close PowerShell, open a new one and re-run.' }
}
Say ('Using Python ' + $py.Version + ' at ' + $py.Path) 'Green'
$Py = $py.Path   # same variable: PowerShell names ignore case

# ---------------------------------------------------------------- 2. git
Stage '2. Git'
if (-not (Has 'git')) {
    Say 'Git is not installed.' 'Yellow'
    if (-not (Has 'winget')) { Fail 'winget is not available. Install Git for Windows from git-scm.com, then re-run.' }
    if (Ask 'Install Git for Windows from the official winget source (Git.Git)? winget will show its license prompt.') {
        & winget install -e --id Git.Git --source winget
        Refresh-Path
    }
    if (-not (Has 'git')) { Fail 'Git is still not available. If it just installed, open a new PowerShell and re-run.' }
}
Say ('Using ' + (& git --version)) 'Green'

# ---------------------------------------------------------------- 3. toolchain
Stage '3. cmake-clang toolchain'
function Find-Toolchain([string]$Root) {
    if (-not (Test-Path -LiteralPath $Root)) { return $null }
    $hits = @(Get-ChildItem -LiteralPath $Root -Recurse -Depth 3 -Filter 'cmake.exe' -ErrorAction SilentlyContinue |
              Where-Object { $_.Directory.Name -eq 'bin' })
    foreach ($h in $hits) {
        $dir = $h.Directory.Parent.FullName
        $bin = Join-Path $dir 'bin'
        if ((Test-Path (Join-Path $bin 'ninja.exe')) -and (Test-Path (Join-Path $bin 'clang.exe'))) { return $dir }
    }
    return $null
}
$TcRoot = Join-Path $RecompRoot 'Toolchain'
# psxrecomp's CLI keeps its own copy of the same pack here and builds with it. Use that one,
# so every tool in a build (compilers, windres, ninja) comes from a single toolchain.
$RetcommTc = Join-Path $HOME '.local\share\retcomm\toolchains\cmake-clang-v1\latest'
$Tc = $null
if ((Test-Path (Join-Path $RetcommTc 'bin\cmake.exe')) -and (Test-Path (Join-Path $RetcommTc 'bin\clang.exe'))) {
    $Tc = $RetcommTc
    Say 'Using the toolchain psxrecomp itself manages (single toolchain for the whole build).' 'Green'
} else {
    $Tc = Find-Toolchain $TcRoot
}
if (-not $Tc) {
    Say ('No complete toolchain (cmake + ninja + clang) under ' + $TcRoot) 'Yellow'
    if (-not (Ask ('Download ' + $ToolchainZipName + ' from github.com/RetroPortingToolKit/RetroPorting-Toolchains (the pack psxrecomp''s own docs point to) and unpack it into ' + $TcRoot + '?'))) {
        Fail ('Toolchain is required. Re-run and answer y, or extract the zip into ' + $TcRoot + ' yourself.')
    }
    $dlDir = Join-Path $RecompRoot 'downloads'
    New-Item -ItemType Directory -Force -Path $dlDir | Out-Null
    $zip = Join-Path $dlDir $ToolchainZipName

    $expected = $null
    try {
        $rel = Invoke-RestMethod -Uri $ToolchainApi -UserAgent 'psxrecomp-setup'
        $asset = $rel.assets | Where-Object { $_.name -eq $ToolchainZipName } | Select-Object -First 1
        Say ('Latest release: ' + $rel.tag_name)
        if ($asset) {
            Say ('Asset: ' + $asset.name + ', ' + [math]::Round($asset.size / 1MB, 1) + ' MB')
            if ($asset.digest -and $asset.digest -like 'sha256:*') { $expected = $asset.digest.Substring(7).ToLower() }
        }
    } catch { Say ('Could not read release info from the GitHub API (' + $_.Exception.Message + '); downloading anyway.') 'Yellow' }

    Say ('Downloading ' + $ToolchainUrl)
    try { Invoke-WebRequest -Uri $ToolchainUrl -OutFile $zip -UseBasicParsing }
    catch { Fail ('Toolchain download failed: ' + $_.Exception.Message) }
    $actual = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLower()
    Say ('Downloaded ' + [math]::Round((Get-Item -LiteralPath $zip).Length / 1MB, 1) + ' MB, SHA256 ' + $actual)
    if ($expected) {
        if ($actual -ne $expected) { Fail ('Toolchain checksum mismatch. Expected ' + $expected) }
        Say 'Checksum matches the one GitHub publishes for this release.' 'Green'
    } else {
        Say 'GitHub did not publish a checksum for this asset, so it could not be verified beyond HTTPS.' 'Yellow'
    }

    if ((Test-Path -LiteralPath $TcRoot) -and (Get-ChildItem -LiteralPath $TcRoot -Force | Select-Object -First 1)) {
        $aside = $TcRoot + '.old-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
        Say ('Existing incomplete Toolchain folder moved aside to ' + $aside) 'Yellow'
        Move-Item -LiteralPath $TcRoot -Destination $aside
    }
    New-Item -ItemType Directory -Force -Path $TcRoot | Out-Null
    Say ('Unpacking into ' + $TcRoot + ' ...')
    $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
    if (Test-Path $tar) { & $tar -xf $zip -C $TcRoot } else { Expand-Archive -LiteralPath $zip -DestinationPath $TcRoot -Force }
    $Tc = Find-Toolchain $TcRoot
    if (-not $Tc) { Fail ('Unpacked the zip but found no bin\cmake.exe + ninja.exe + clang.exe under ' + $TcRoot) }
}
Say ('Toolchain: ' + $Tc) 'Green'

# ---------------------------------------------------------------- 4. environment
Stage '4. Session environment'
$env:PSXRECOMP_TOOLCHAIN_DIR = $Tc
$env:RETCOMM_TOOLCHAIN_DIR = $Tc
$env:Path = (Join-Path $Tc 'bin') + ';' + $env:Path   # toolchain FIRST - avoids Anaconda/Git DLL shadowing
# Same host-library wiring psxrecomp's own CLI does (tools/toolchain_pack.py activate_toolchain_bin):
# the pack keeps zlib and SDL3 under deps\. The release packager assumes MSYS2 and does not set these.
$deps = Join-Path $Tc 'deps'
if (Test-Path (Join-Path $deps 'include\zlib.h')) { $env:ZLIB_ROOT = $deps; Say ('ZLIB_ROOT = ' + $deps) }
foreach ($cfg in 'SDL3Config.cmake', 'SDL3-config.cmake') {
    if (Test-Path (Join-Path $deps ('lib\cmake\SDL3\' + $cfg))) { $env:SDL3_DIR = Join-Path $deps 'lib\cmake\SDL3'; Say ('SDL3_DIR = ' + $env:SDL3_DIR); break }
}
Run-Native $Py    @('--version') 'python --version'
Run-Native 'git'   @('--version') 'git --version'
Run-Native 'cmake' @('--version') 'cmake --version'
Run-Native 'ninja' @('--version') 'ninja --version'
Run-Native 'clang' @('--version') 'clang --version'
foreach ($t in 'gcc', 'bash') {
    $c = Get-Command $t -ErrorAction SilentlyContinue
    if ($c) { Say ('(info) ' + $t + ' resolves to ' + $c.Source) } else { Say ('(info) ' + $t + ' is not on PATH') }
}

# ---------------------------------------------------------------- 5. project
Stage '5. The title'
if (-not $IsNew) {
    Say 'It already exists, so it is built as it stands with its own psxrecomp.' 'Green'
} else {
    if ((Test-Path -LiteralPath $Project) -and (Get-ChildItem -LiteralPath $Project -Force | Select-Object -First 1)) {
        $aside = $Project + '.failed-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
        Say 'That folder has files in it but no title.toml, as if an earlier attempt stopped halfway.' 'Yellow'
        if (-not (Ask ('Rename it to ' + $aside + ' and start fresh? (nothing is deleted)'))) { Fail 'Stopped so the existing folder is left untouched.' }
        Move-Item -LiteralPath $Project -Destination $aside
    }
    Run-Native 'git' @('-C', $Framework, 'submodule', 'update', '--init', '--recursive') 'Framework submodules'
    $addArgs = @((Join-Path $Framework 'tools\title.py'), 'add', '--project-root', $Project, '--disc', $Disc)
    if ($Source) { $addArgs += @('--source', $Source) }
    if ($Branch) { $addArgs += @('--branch', $Branch) }
    Run-Native $Py $addArgs 'title.py add (create project + generate code)'
    Say 'Project created and code generated.' 'Green'
}
$TitleTools = Join-Path $Project 'psxrecomp\tools'
if (-not (Test-Path -LiteralPath (Join-Path $TitleTools 'title.py'))) {
    Fail ('The title has no psxrecomp in it. Run: git -C "' + $Project + '" submodule update --init --recursive')
}
# No double quotes inside: Windows PowerShell drops them from native arguments.
$read = "import sys;sys.path.insert(0,sys.argv[1]);from pathlib import Path;from title_project import load_title;t=load_title(Path(sys.argv[2]))['title'];print(t['executable']);print(t['name'])"
$info = @(& $Py -c $read $TitleTools $Project)
if ($LASTEXITCODE -ne 0 -or $info.Count -lt 2) { Fail 'Could not read title.toml and game.toml.' }
$ExeName = $info[0] + '.exe'
Say ('Title: ' + $info[1] + ' (' + $ExeName + ')') 'Green'

# ---------------------------------------------------------------- 6. BIOS
function Test-Scph1001([string]$Path) {
    if (-not $Path -or -not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    if ((Get-Item -LiteralPath $Path).Length -ne 524288) { return $false }
    return ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLower() -eq $Scph1001Sha256)
}
function Find-Scph1001 {
    $roots = @(
        (Join-Path $HOME 'Documents\DuckStation\bios'),
        (Join-Path $env:LOCALAPPDATA 'DuckStation\bios'),
        (Join-Path $env:APPDATA 'RetroArch\system'),
        'C:\RetroArch-Win64\system', 'C:\RetroArch\system',
        (Join-Path $HOME 'Downloads')
    ) | Where-Object { $_ -and (Test-Path -LiteralPath $_) }
    $found = New-Object System.Collections.ArrayList
    foreach ($r in $roots) {
        Say ('  looking in ' + $r)
        Get-ChildItem -LiteralPath $r -Recurse -Depth 6 -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Length -eq 524288 -and $_.FullName -notmatch '\\(\.git|build)\\' } |
            ForEach-Object { if (Test-Scph1001 $_.FullName) { [void]$found.Add($_.FullName) } }
    }
    return @($found | Select-Object -Unique)
}

$BuildMode = $Mode
$ExtraArgs = @()
$biosPath = $null
if ((-not $SkipBuild -or $Package) -and $Mode -eq 'release') {
    Stage '6. Retail BIOS for the release build'
    Say 'A release build also compiles the SCPH-1001 v2.2 BIOS as a second, optional backend, so it needs your own dump of it.'
    Say 'The file is only read during the build. It is never copied into the game or any package. OpenBIOS stays the default.'
    if (-not $Bios) { $Bios = $Settings.bios }
    if ($Bios) {
        if (Test-Scph1001 $Bios) { $biosPath = $Bios }
        else { Say ('This file is not SCPH-1001 v2.2 (wrong size or SHA-256): ' + $Bios) 'Yellow' }
    }
    if (-not $biosPath -and -not $NoRetailBios) {
        if (Ask 'Search your emulator BIOS folders and Downloads for it? (matched by exact SHA-256; nothing is moved or copied)') {
            $hits = @(Find-Scph1001)
            if ($hits.Count -gt 0) {
                foreach ($h in $hits) { Say ('  match: ' + $h) 'Green' }
                if (Ask ('Use ' + $hits[0] + '?')) { $biosPath = $hits[0] }
            } else { Say 'No SCPH-1001 v2.2 file found in those places.' 'Yellow' }
        }
    }
    if (-not $biosPath -and -not $NoRetailBios) {
        $p = Read-Host 'Paste the full path to your SCPH-1001 v2.2 BIOS file, or just press Enter to skip'
        $script:W.WriteLine('BIOS path entered: ' + $p)
        if ($p) {
            $p = $p.Trim().Trim('"')
            if (Test-Scph1001 $p) { $biosPath = $p }
            else { Say 'That file is not SCPH-1001 v2.2 (wrong size or SHA-256), so it cannot be used.' 'Yellow' }
        }
    }
    if ($biosPath) {
        Save-Setting 'bios' $biosPath
        Say ('Using BIOS: ' + $biosPath) 'Green'
        $ExtraArgs = @('--bios', $biosPath)
    } else {
        Say 'No retail BIOS, so this will be a local test build with only the bundled OpenBIOS.' 'Yellow'
        Say 'That is psxrecomp''s "quick" mode, forced to an optimized Release compile (quick alone compiles as Debug, which the docs call unusably slow).'
        if (-not (Ask 'Continue with the OpenBIOS-only test build?')) {
            Fail 'Stopped. Release builds need SCPH-1001 v2.2. Re-run with -Bios "<path to your dump>" when you have it.'
        }
        $BuildMode = 'quick'
    }
}
if ($BuildMode -eq 'quick') { $ExtraArgs = @('--cmake-arg=-DCMAKE_BUILD_TYPE=Release') }

# ---------------------------------------------------------------- 7. build
if ($SkipBuild) {
    Say ''; Say 'Skipping the build (-SkipBuild).' 'Yellow'
} else {
    Stage ('7. Building (' + $BuildMode + ') - this is the long step')
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Push-Location -LiteralPath $Project
    Run-Native $Py (@('psxrecomp\tools\title.py', 'build', '--project-root', '.', '--mode', $BuildMode, '--disc', $Disc) + $ExtraArgs) 'title.py build'
    Pop-Location
    $sw.Stop()
    Say ('Build finished in ' + [math]::Round($sw.Elapsed.TotalMinutes, 1) + ' minutes.') 'Green'

    # ------------------------------------------------------------ 8. result
    Stage '8. Result'
    $buildDir = Join-Path $Project ('build\' + $BuildMode)
    $exes = @(Get-ChildItem -LiteralPath $buildDir -Recurse -Filter $ExeName -ErrorAction SilentlyContinue |
              Where-Object { $_.FullName.Substring($buildDir.Length) -notmatch '[\\/](CMakeFiles|_deps|psxrecomp|overlay_toolchain)[\\/]' } |
              Sort-Object LastWriteTime -Descending)
    if ($exes.Count -eq 0) { Fail ('Build reported success but no ' + $ExeName + ' was found under ' + $buildDir) }
    foreach ($e in $exes) { Say ('  ' + $e.FullName + '  (' + [math]::Round($e.Length / 1MB, 1) + ' MB)') 'Green' }
    $game = $exes[0].FullName
    Save-Log
    if (Ask ('Launch ' + (Split-Path $game -Leaf) + ' now?')) {
        Start-Process -FilePath $game -WorkingDirectory (Split-Path $game)
    }
}

# ---------------------------------------------------------------- 9. git
Stage '9. Saving the project in git'
foreach ($name in 'psxrecomp', 'recomp-ui') {
    $changed = @(& git -C (Join-Path $Project $name) status --porcelain --untracked-files=no 2>$null)
    if ($changed.Count -gt 0) {
        Say ($name + ' has uncommitted changes. Commit them on a branch in that repository; packaging refuses them:') 'Yellow'
        foreach ($l in $changed) { Say ('  ' + $l) }
    }
}
$hasCommit = $true
& git -C $Project rev-parse --verify HEAD 2>$null | Out-Null
if ($LASTEXITCODE -ne 0) { $hasCommit = $false }
$pending = @(& git -C $Project status --porcelain --untracked-files=all --ignore-submodules=dirty 2>$null)
if ($pending.Count -eq 0) {
    Say 'Nothing to commit - the project is already saved.' 'Green'
} else {
    Say 'Files that would be committed:'
    foreach ($l in $pending) { Say ('  ' + $l) }
    $bad = @($pending | Where-Object { $_ -match '(^|[ /\\"])(disc|build|saves|\.cache|dist|build-package)[/\\]' -or $_ -match '\.(bin|cue|chd|iso|img|mcr|mcd)"?$' -or $_ -match 'overlay_captures\.json' })
    if ($bad.Count -gt 0) {
        foreach ($l in $bad) { Say ('  not allowed: ' + $l) 'Red' }
        Fail 'Refusing to commit: game data, build output or saves would be included. Add them to .gitignore.'
    }
    $label = 'Commit these changes'
    if (-not $hasCommit) { $label = 'Make the first commit of the project' }
    if (Ask ($label + '? (local only - nothing is pushed or uploaded)')) {
        $gname = (& git -C $Project config user.name)
        $gmail = (& git -C $Project config user.email)
        if (-not $gname -or -not $gmail) {
            Say 'Git needs a name and email to sign commits. These are saved for this project only.' 'Yellow'
            if (-not $gname) { $gname = Read-Host 'Name for commits'; Run-Native 'git' @('-C', $Project, 'config', 'user.name', $gname) 'git config user.name' }
            if (-not $gmail) { $gmail = Read-Host 'Email for commits (any address; GitHub noreply works)'; Run-Native 'git' @('-C', $Project, 'config', 'user.email', $gmail) 'git config user.email' }
        }
        $msg = 'Update title'
        if (-not $hasCommit) { $msg = 'Title scaffold' }
        Run-Native 'git' @('-C', $Project, 'add', '-A') 'git add'
        Run-Native 'git' @('-C', $Project, 'commit', '-m', $msg) 'git commit'
        Run-Native 'git' @('-C', $Project, 'log', '--oneline', '-3') 'git log'
    }
}

# ---------------------------------------------------------------- 10. package
if ($Package) {
    Stage ('10. Player package (' + $Channel + ' channel)')
    if (-not $biosPath) { Fail 'Packaging compiles both BIOS backends, so it needs your SCPH-1001 v2.2 dump. Re-run with -Package and answer y to the BIOS search.' }
    Say 'This runs psxrecomp''s own release packager: a fresh optimized build, then gates that refuse disc images,'
    Say 'retail BIOS files, saves or generated C in the package, then a ZIP plus .sha256 that it re-verifies.'
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Push-Location -LiteralPath $Project
    Run-Native $Py @('psxrecomp\tools\package_title_release.py', 'package', '--channel', $Channel, '--root', '.',
        '--platform', 'windows', '--bios', $biosPath, '--toolchain-bin', (Join-Path $Tc 'bin')) 'package_title_release.py'
    Pop-Location
    $sw.Stop()
    Say ('Packaging finished in ' + [math]::Round($sw.Elapsed.TotalMinutes, 1) + ' minutes.') 'Green'
    $zip = Get-ChildItem -LiteralPath (Join-Path $Project 'dist') -Filter '*.zip' -ErrorAction SilentlyContinue |
           Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $zip) { Fail 'Packager reported success but no .zip was found in dist\' }
    Say ('Package: ' + $zip.FullName + '  (' + [math]::Round($zip.Length / 1MB, 1) + ' MB)') 'Green'
    if (Test-Path -LiteralPath ($zip.FullName + '.sha256')) { Say ('Checksum: ' + (Get-Content -LiteralPath ($zip.FullName + '.sha256') -Raw).Trim()) }
    if (Ask 'Extract it into a brand-new folder and launch it, exactly as a new player would?') {
        $dest = Join-Path $RecompRoot ('player-test\' + $zip.BaseName + '-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        Expand-Archive -LiteralPath $zip.FullName -DestinationPath $dest
        $exe = Get-ChildItem -LiteralPath $dest -Recurse -Filter $ExeName | Select-Object -First 1
        if (-not $exe) { Fail ('No ' + $ExeName + ' inside the package (extracted to ' + $dest + ')') }
        Say ('Fresh player copy: ' + $exe.DirectoryName) 'Green'
        Say 'It has never seen your disc or settings.' 'Cyan'
        Start-Process -FilePath $exe.FullName -WorkingDirectory $exe.DirectoryName
    }
}

Say ''
Say ('All done. Log: ' + $Log) 'Cyan'
Save-Log
$script:W.Close()
