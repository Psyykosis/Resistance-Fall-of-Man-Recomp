# Resistance: Fall of Man - native PC port: setup.
#
# Setup.bat opens this as a window (the default). It:
#   1. installs the free build tools (Visual Studio Build Tools, LLVM, CMake,
#      Ninja, Python) with winget, if they are missing
#   2. finds YOUR copy of the game (a PS3 disc dump folder, a decrypted .iso, or
#      the game RPCS3 already knows about). A folder is used where it is, nothing
#      is copied; an .iso is copied out once into gamefiles\
#   3. decrypts the game's two program files and regenerates the port's game
#      code from them (tools\rfom_regen.py)
#   4. builds the game (build.bat)
#
# Nothing from the game is downloaded: everything game-specific comes from the
# copy you point it at. Run it again any time; finished steps are skipped.
#
#   Setup.bat            the setup window
#   Setup.bat console    the same steps in a console, no window
#   Setup.bat update     download the newest release from GitHub, put it in
#                        place, then run setup again (the launcher's Update button)
#   (setup.ps1 -Worker -GameDir <path> / -Worker -ApplyUpdate are what the window
#    runs behind the scenes)

param([switch]$Worker, [switch]$Console, [string]$GameDir = '', [switch]$Update, [switch]$ApplyUpdate, [switch]$AutoStart)

# 'Continue': tools like python/winget print warnings on stderr, which
# PowerShell 5 would otherwise turn into a fatal error. Every step checks
# its own result instead.
$ErrorActionPreference = 'Continue'
# GitHub needs TLS 1.2, which Windows PowerShell 5 doesn't always offer by default
try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch {}
$ProgressPreference = 'SilentlyContinue'
$ScriptPath = $MyInvocation.MyCommand.Path
$Port = Split-Path -Parent $ScriptPath
Set-Location $Port
$env:PYTHONUTF8 = '1'
New-Item -ItemType Directory -Force -Path (Join-Path $Port 'logs') | Out-Null

# The supported version: Resistance: Fall of Man, BCUS98107 (US disc), v1.00.
$TitleId = 'BCUS98107'
$Sha1 = @{ 'EBOOT.elf' = 'a33494999e0bc60296bb7ab159d4da420f4e25e5'; 'game.elf' = '45cca7e7ec8e3cec0b9bccc1d204f3cf7159b468' }
$GamePathFile = Join-Path $Port 'gamepath.txt'
$Repo = 'Psyykosis/Resistance-Fall-of-Man-Recomp'
$Legacy = Join-Path $Port 'gamefiles'

# =====================================================================
# Finding the game (shared by the window and the worker)
# =====================================================================

# What kind of thing a path is, as far as setup cares.
#   @{ Ok = $true;  Kind = 'folder'|'iso'; Root = <folder containing PS3_GAME, or the .iso> }
#   @{ Ok = $false; Why = <plain-language reason> }
function Test-GameRoot([string]$root) {
    $usr = Join-Path $root 'PS3_GAME\USRDIR'
    if (-not (Test-Path -LiteralPath (Join-Path $usr 'game.self')) -or -not (Test-Path -LiteralPath (Join-Path $usr 'EBOOT.BIN'))) {
        return @{ Ok = $false; Why = "No PS3_GAME\USRDIR\game.self in that folder." }
    }
    $sfo = Join-Path $root 'PS3_GAME\PARAM.SFO'
    if (Test-Path -LiteralPath $sfo) {
        $t = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($sfo))
        if ($t -notmatch $TitleId) {
            if ($t -match 'BCES00001|BCJS|BCAS|BCKS|BCES') { return @{ Ok = $false; Why = "That's a different region of the game. Only the US disc ($TitleId) is supported for now." } }
            return @{ Ok = $false; Why = "That isn't Resistance: Fall of Man US ($TitleId)." }
        }
    }
    # A decrypted dump still has SELF files ("SCE" header). A raw disc image's
    # files come out as noise until it is decrypted.
    try {
        $fs = [IO.File]::OpenRead((Join-Path $usr 'EBOOT.BIN')); $b = New-Object byte[] 4; [void]$fs.Read($b, 0, 4); $fs.Close()
        if (-not ($b[0] -eq 0x53 -and $b[1] -eq 0x43 -and $b[2] -eq 0x45)) {
            return @{ Ok = $false; Why = "The game files are still encrypted (a raw disc dump). Use a decrypted copy: the extracted folder RPCS3 uses, or a decrypted .iso." }
        }
    } catch { return @{ Ok = $false; Why = "Could not read EBOOT.BIN in that folder." } }
    return @{ Ok = $true; Kind = 'folder'; Root = $root }
}

# Accepts the folder people actually pick: the dump folder, PS3_GAME, USRDIR, a
# folder a level or three above the dump, or an .iso file.
function Resolve-GameSource([string]$p) {
    if (-not $p) { return @{ Ok = $false; Why = "Nothing picked." } }
    $p = $p.Trim().Trim('"').TrimEnd('\', '/')
    if ($p -match '^[A-Za-z]:$') { $p += '\' }
    if (-not (Test-Path -LiteralPath $p)) { return @{ Ok = $false; Why = "That path doesn't exist: $p" } }
    if ((Get-Item -LiteralPath $p).PSIsContainer -eq $false) {
        if ($p -match '\.iso$') { return @{ Ok = $true; Kind = 'iso'; Root = $p } }
        $p = Split-Path -Parent $p    # a file inside the dump (EBOOT.BIN, PARAM.SFO...)
    }
    $leaf = Split-Path -Leaf $p
    if ($leaf -ieq 'USRDIR') { $p = Split-Path -Parent (Split-Path -Parent $p) }
    elseif ($leaf -ieq 'PS3_GAME') { $p = Split-Path -Parent $p }
    if (Test-Path -LiteralPath (Join-Path $p 'PS3_GAME')) { return Test-GameRoot $p }
    # look a few levels down (zips often unpack to Name\Name\PS3_GAME)
    $first = $null
    foreach ($d in (Get-ChildItem -LiteralPath $p -Directory -Recurse -Depth 3 -Filter 'PS3_GAME' -ErrorAction SilentlyContinue)) {
        $r = Test-GameRoot $d.Parent.FullName
        if ($r.Ok) { return $r }
        if (-not $first) { $first = $r }
    }
    if ($first) { return $first }
    $iso = Get-ChildItem -LiteralPath $p -File -Filter '*.iso' -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($iso) { return @{ Ok = $true; Kind = 'iso'; Root = $iso.FullName } }
    return @{ Ok = $false; Why = "No PS3_GAME folder in there. Pick the folder of your disc dump (the one with PS3_GAME in it), or the .iso." }
}

# RPCS3 keeps a list of the disc games it has booted (games.yml). Look for
# RPCS3 in the usual places and read where it has the game.
function Find-Rpcs3Game {
    $dirs = New-Object System.Collections.Generic.List[string]
    if ($env:APPDATA) { $dirs.Add((Join-Path $env:APPDATA 'rpcs3')) }
    $roots = @((Split-Path -Parent $Port), (Split-Path -Parent (Split-Path -Parent $Port)), 'C:\Games', "$env:USERPROFILE\Desktop",
               "$env:USERPROFILE\Downloads", "$env:USERPROFILE\Documents", "$env:ProgramFiles\RPCS3", "$env:LOCALAPPDATA\Programs")
    foreach ($r in $roots) {
        if (-not $r -or -not (Test-Path -LiteralPath $r)) { continue }
        foreach ($e in (Get-ChildItem -LiteralPath $r -File -Recurse -Depth 2 -Filter 'rpcs3.exe' -ErrorAction SilentlyContinue)) {
            $dirs.Add($e.DirectoryName)
        }
    }
    foreach ($d in ($dirs | Select-Object -Unique)) {
        foreach ($y in @((Join-Path $d 'config\games.yml'), (Join-Path $d 'games.yml'))) {
            if (-not (Test-Path -LiteralPath $y)) { continue }
            foreach ($line in (Get-Content -LiteralPath $y -ErrorAction SilentlyContinue)) {
                if ($line -match "^\s*$($TitleId)\s*:\s*(.+?)\s*$") {
                    $g = $Matches[1].Trim().Trim('"', "'").Replace('/', '\')
                    $r = Resolve-GameSource $g
                    if ($r.Ok) { $r.From = 'RPCS3'; return $r }
                }
            }
        }
        $disc = Join-Path $d "dev_hdd0\disc\$TitleId"
        if (Test-Path -LiteralPath $disc) { $r = Resolve-GameSource $disc; if ($r.Ok) { $r.From = 'RPCS3'; return $r } }
    }
    return $null
}

# Folders next to the port folder that hold the dump (people often unzip both
# into the same place).
function Find-NearbyGame {
    foreach ($r in @((Split-Path -Parent $Port), 'C:\Games')) {
        if (-not $r -or -not (Test-Path -LiteralPath $r)) { continue }
        foreach ($d in (Get-ChildItem -LiteralPath $r -Directory -Recurse -Depth 3 -Filter 'PS3_GAME' -ErrorAction SilentlyContinue)) {
            if ($d.FullName.StartsWith($Port, [StringComparison]::OrdinalIgnoreCase)) { continue }
            $t = Test-GameRoot $d.Parent.FullName
            if ($t.Ok) { $t.From = 'nearby'; return $t }
        }
    }
    return $null
}

# The game this install already uses, if any.
function Get-CurrentGame {
    if (Test-Path -LiteralPath $GamePathFile) {
        $g = (Get-Content -LiteralPath $GamePathFile -TotalCount 1)
        if ($g) { $t = Test-GameRoot $g.Trim(); if ($t.Ok) { $t.From = 'current'; return $t } }
    }
    if (Test-Path -LiteralPath (Join-Path $Legacy 'PS3_GAME\USRDIR\EBOOT.BIN')) {
        return @{ Ok = $true; Kind = 'legacy'; Root = $Legacy; From = 'current' }
    }
    return $null
}

function Get-BuildEstimate {
    $n = [Environment]::ProcessorCount
    if ($n -ge 16) { return '15-25 minutes' }
    if ($n -ge 12) { return '20-35 minutes' }
    if ($n -ge 8)  { return '30-45 minutes' }
    return '45-75 minutes'
}

# =====================================================================
# Updates (GitHub releases)
# =====================================================================
# VERSION holds this copy's release number ("0.96"). Releases are tagged "v0.96"
# and carry a ResistancePort-v0.96.zip.
function Get-LocalVersion {
    $f = Join-Path $Port 'VERSION'
    if (-not (Test-Path -LiteralPath $f)) { return $null }
    $t = (Get-Content -LiteralPath $f -TotalCount 1)
    if ($t) { return $t.Trim() } else { return $null }
}
function ConvertTo-Ver([string]$t) {
    $t = "$t".Trim().TrimStart('v', 'V')
    try { return [version]($t + $(if ($t -notmatch '\.') { '.0' } else { '' })) } catch { return $null }
}
# @{ Tag; Version; Url } of the newest release when it is newer than this copy, else $null
function Get-UpdateInfo {
    $cur = ConvertTo-Ver (Get-LocalVersion)
    if (-not $cur) { return $null }
    $rel = Invoke-RestMethod -UseBasicParsing -TimeoutSec 15 -Headers @{ 'User-Agent' = 'RFoM-PC-port-setup' } -Uri "https://api.github.com/repos/$Repo/releases/latest"
    $new = ConvertTo-Ver $rel.tag_name
    if (-not $new -or $new -le $cur) { return $null }
    $asset = $rel.assets | Where-Object { $_.name -like 'ResistancePort*.zip' } | Select-Object -First 1
    if (-not $asset) { $asset = $rel.assets | Where-Object { $_.name -like '*.zip' } | Select-Object -First 1 }
    if (-not $asset) { return $null }
    return @{ Tag = $rel.tag_name; Version = "$new"; Url = $asset.browser_download_url }
}
# Download the newest release and copy it over this folder. Your settings, key
# bindings, game folder choice, saves, and everything already built stay.
function Apply-Update {
    function UInfo($t) { if ($Worker) { Write-Host "@@INFO $t" } else { Write-Host "   $t" } }
    function UFail($t) { if ($Worker) { Write-Host "@@FAIL $t"; exit 1 } else { Write-Host "UPDATE STOPPED: $t" -ForegroundColor Red; Read-Host "Press Enter to close"; exit 1 } }
    UInfo "Checking GitHub for the newest version..."
    $u = $null
    try { $u = Get-UpdateInfo } catch { UFail "Couldn't reach GitHub to check for updates ($($_.Exception.Message))." }
    if (-not $u) { UInfo "Already up to date."; if ($Worker) { Write-Host "@@UPDATED" }; exit 0 }
    $zip = Join-Path $env:TEMP 'rfom_update.zip'
    $tmp = Join-Path $env:TEMP 'rfom_update'
    UInfo "Downloading $($u.Tag)..."
    try { Invoke-WebRequest -UseBasicParsing -Uri $u.Url -OutFile $zip -Headers @{ 'User-Agent' = 'RFoM-PC-port-setup' } }
    catch { UFail "The download didn't work ($($_.Exception.Message)). Nothing was changed - try again later." }
    UInfo "Unpacking..."
    if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
    try { Expand-Archive -LiteralPath $zip -DestinationPath $tmp -Force } catch { UFail "The downloaded zip couldn't be opened. Nothing was changed - try again later." }
    $src = Get-ChildItem -LiteralPath $tmp -Recurse -Depth 2 -Filter 'setup.ps1' -File | Select-Object -First 1
    if (-not $src) { UFail "The downloaded zip doesn't look like this port. Nothing was changed." }
    $src = $src.DirectoryName
    UInfo "Putting $($u.Tag) in place (your settings, key bindings and game stay as they are)..."
    & robocopy $src $Port /E /NFL /NDL /NJH /NJS /NP /R:2 /W:1 `
        /XF settings.ini settings.bat controls.txt mouselook.cfg gamepath.txt `
        /XD gamefiles hdd0 hdd1 logs game build build_game build_regen recompiled recompiled_game gamedata shadercache | Out-Null
    if ($LASTEXITCODE -ge 8) { UFail "Copying the update into place failed (robocopy code $LASTEXITCODE). Close the game and the launcher and try again." }
    Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
    [IO.File]::WriteAllText((Join-Path $Port 'update_pending.txt'), "$($u.Tag)")
    UInfo "Updated to $($u.Tag). Rebuilding what changed next."
    if ($Worker) { Write-Host "@@UPDATED" }
    exit 0
}

# What the game code is generated from (this port's lifters, hooks and the
# toolkit's tools). When an update changes any of it, the code is regenerated.
function Get-RegenStamp {
    $files = @()
    $files += Get-ChildItem -LiteralPath (Join-Path $Port 'tools') -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.py', '.json' }
    $files += Get-ChildItem -LiteralPath (Join-Path $Port 'tools\hooks') -File -Recurse -ErrorAction SilentlyContinue
    $files += Get-ChildItem -LiteralPath (Join-Path $Port 'ps3recomp\tools') -File -Recurse -ErrorAction SilentlyContinue | Where-Object { $_.FullName -notmatch '\\__pycache__\\' }
    $sb = New-Object Text.StringBuilder
    foreach ($f in ($files | Sort-Object FullName)) {
        [void]$sb.Append($f.FullName.Substring($Port.Length)).Append('=').Append((Get-FileHash -Algorithm SHA1 -LiteralPath $f.FullName).Hash).Append(';')
    }
    $sha = [Security.Cryptography.SHA1]::Create()
    return ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($sb.ToString())))).Replace('-', '')
}

# =====================================================================
# The setup steps (console mode and the window's worker)
# =====================================================================
function Run-Setup {
    try { Start-Transcript -Path (Join-Path $Port 'logs\setup.log') -Force | Out-Null } catch {}

    function Step($n, $t) { Write-Host ""; if ($Worker) { Write-Host "@@STEP $n" }; Write-Host "== $n/5  $t" -ForegroundColor Cyan }
    function Info($t) { if ($Worker) { Write-Host "@@INFO $t" } else { Write-Host "   $t" } }
    function Fail($t) {
        Write-Host ""
        if ($Worker) { Write-Host "@@FAIL $t"; try { Stop-Transcript | Out-Null } catch {}; exit 1 }
        Write-Host "SETUP STOPPED: $t" -ForegroundColor Red
        Write-Host "Nothing is lost - fix the problem above and run Setup.bat again. (Full log: logs\setup.log)"
        try { Stop-Transcript | Out-Null } catch {}
        Read-Host "Press Enter to close"; exit 1
    }
    function Refresh-Path {
        $m = [Environment]::GetEnvironmentVariable('Path', 'Machine'); $u = [Environment]::GetEnvironmentVariable('Path', 'User')
        $env:Path = "$m;$u;$env:LOCALAPPDATA\Microsoft\WinGet\Links;C:\Program Files\LLVM\bin;C:\Program Files\CMake\bin"
    }
    function Have($cmd) { return [bool](Get-Command $cmd -ErrorAction SilentlyContinue) }
    function Winget-Install($id, $label, $extra) {
        if (-not (Have 'winget')) { Fail "winget is not available. Install 'App Installer' from the Microsoft Store, then run Setup again." }
        Info "Installing $label (this can take several minutes; Windows may ask for permission)..."
        $a = @('install', '--id', $id, '-e', '--accept-package-agreements', '--accept-source-agreements', '--silent')
        if ($extra) { $a += $extra }
        & winget @a | Out-Host
        Refresh-Path
    }
    function Sha1Of($p) { (Get-FileHash -Algorithm SHA1 -LiteralPath $p).Hash.ToLower() }

    Write-Host "Resistance: Fall of Man - PC port setup" -ForegroundColor Yellow
    Write-Host "Folder: $Port"
    Write-Host "First build on this PC ($([Environment]::ProcessorCount) CPU threads): about $(Get-BuildEstimate), plus tool installs if needed."

    # ------------------------------------------------------------ 1. tools
    Step 1 "Build tools"
    Refresh-Path
    $py = $null
    foreach ($c in @('py', 'python')) {
        if (Have $c) {
            $v = & $c -c "import sys; print(sys.version_info[0]*100+sys.version_info[1])" 2>$null
            if ($LASTEXITCODE -eq 0 -and ("$v".Trim() -match '^\d+$') -and [int]"$v".Trim() -ge 310) { $py = $c; break }
        }
    }
    if (-not $py) { Winget-Install 'Python.Python.3.12' 'Python 3.12'; if (Have 'py') { $py = 'py' } elseif (Have 'python') { $py = 'python' } else { Fail "Python did not install." } }
    Info "Python: OK"
    & $py -c "import Crypto" 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Info "Installing pycryptodome (for decrypting the game files)..."
        & $py -m pip install --user --quiet --disable-pip-version-check pycryptodome 2>&1 | Out-Host
        & $py -c "import Crypto" 2>$null | Out-Null
        if ($LASTEXITCODE -ne 0) { Fail "Could not install the Python package pycryptodome." }
    }
    if (-not (Have 'cmake')) { Winget-Install 'Kitware.CMake' 'CMake' }
    if (-not (Have 'ninja')) { Winget-Install 'Ninja-build.Ninja' 'Ninja' }
    if (-not (Have 'clang-cl')) { Winget-Install 'LLVM.LLVM' 'LLVM (clang)' }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = $null
    if (Test-Path $vswhere) { $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
    if (-not $vs) {
        Winget-Install 'Microsoft.VisualStudio.2022.BuildTools' 'Visual Studio 2022 Build Tools (C++), the biggest one' @('--override', '--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended')
        if (Test-Path $vswhere) { $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
        if (-not $vs) { Fail "Visual Studio Build Tools did not install (C++ workload)." }
    }
    foreach ($c in @('cmake', 'ninja', 'clang-cl')) { if (-not (Have $c)) { Fail "$c is still missing after installing it. Restart the PC and run Setup again." } }
    Info "Visual Studio C++ tools, LLVM, CMake, Ninja: OK"

    # ------------------------------------------------------------ 2. game copy
    Step 2 "Your copy of the game"
    $src = $null
    if ($GameDir) {
        $src = Resolve-GameSource $GameDir
        if (-not $src.Ok) { Fail $src.Why }
    } else {
        $src = Get-CurrentGame
        if (-not $src) { $src = Find-Rpcs3Game; if ($src) { Info "Found the game through RPCS3: $($src.Root)" } }
        if (-not $src) { $src = Find-NearbyGame; if ($src) { Info "Found the game: $($src.Root)" } }
        if (-not $src) {
            if ($Worker) { Fail "No game picked." }
            Info "Pick the folder of your Resistance: Fall of Man ($TitleId) disc dump -"
            Info "the folder that contains PS3_GAME (and usually PS3_DISC.SFB)."
            Add-Type -AssemblyName System.Windows.Forms
            $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
            $dlg.Description = 'Select your Resistance: Fall of Man disc dump (the folder containing PS3_GAME)'
            if ($dlg.ShowDialog() -ne 'OK') { Fail "No game folder picked." }
            $src = Resolve-GameSource $dlg.SelectedPath
            if (-not $src.Ok) { Fail $src.Why }
        }
    }
    # A folder on a CD/DVD drive (usually a mounted .iso) goes away again too.
    if ($src.Kind -eq 'folder') {
        try { $dt = (New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($src.Root))).DriveType } catch { $dt = $null }
        if ("$dt" -eq 'CDRom') {
            Info "That's a disc drive (or a mounted .iso), which won't always be there - copying the game into gamefiles\ once (about 16 GB)..."
            $free = (Get-PSDrive -Name ([IO.Path]::GetPathRoot($Port).Substring(0, 1))).Free
            if ($free -lt 18GB) { Fail "Not enough free space to copy the game here (needs about 17 GB)." }
            & robocopy $src.Root $Legacy /E /NFL /NDL /NJH /NJS /NP | Out-Null
            if ($LASTEXITCODE -ge 8) { Fail "Copying the game files failed (robocopy code $LASTEXITCODE). Is there enough free space?" }
            $src = @{ Ok = $true; Kind = 'folder'; Root = $Legacy }
        }
    }
    if ($src.Kind -eq 'iso') {
        # A mounted image goes away again, so an .iso is copied out once.
        Info "Opening $($src.Root)..."
        $img = $null
        try { $img = Mount-DiskImage -ImagePath $src.Root -PassThru -ErrorAction Stop } catch { Fail "Windows could not open that .iso ($_). Double-click it in Explorer to open it as a drive, then pick that drive as your game folder." }
        $letter = ($img | Get-Volume).DriveLetter
        if (-not $letter) { Dismount-DiskImage -ImagePath $src.Root | Out-Null; Fail "The .iso opened but has no drive letter." }
        $t = Test-GameRoot "$($letter):\"
        if (-not $t.Ok) { Dismount-DiskImage -ImagePath $src.Root | Out-Null; Fail $t.Why }
        $free = (Get-PSDrive -Name ([IO.Path]::GetPathRoot($Port).Substring(0, 1))).Free
        if ($free -lt 18GB) { Dismount-DiskImage -ImagePath $src.Root | Out-Null; Fail "Not enough free space to unpack the .iso here (needs about 17 GB)." }
        Info "Copying the game out of the .iso into gamefiles\ (about 16 GB, this takes a while)..."
        & robocopy "$($letter):\" $Legacy /E /NFL /NDL /NJH /NJS /NP | Out-Null
        $rc = $LASTEXITCODE
        Dismount-DiskImage -ImagePath $src.Root | Out-Null
        if ($rc -ge 8) { Fail "Copying the game files failed (robocopy code $rc). Is there enough free space?" }
        $src = @{ Ok = $true; Kind = 'folder'; Root = $Legacy }
    }
    if ($src.Kind -eq 'legacy') {
        # installs from before v0.96 copied the game into gamefiles\ and keep using it there
        $root = $Legacy
        Info "Using the game copy in gamefiles\ (from an earlier setup)."
    } else {
        $root = $src.Root
        [IO.File]::WriteAllText($GamePathFile, $root, [Text.Encoding]::Default)
        Info "Using your game where it is (nothing is copied or changed there): $root"
    }
    # the PS3's hard-drive folders the game writes to: in the port folder, never in your game copy
    if ($src.Kind -eq 'legacy') {
        New-Item -ItemType Directory -Force -Path (Join-Path $Legacy "cache\$TitleId"), (Join-Path $Legacy "game\$TitleId\USRDIR") | Out-Null
    } else {
        New-Item -ItemType Directory -Force -Path (Join-Path $Port "hdd0\game\$TitleId\USRDIR"), (Join-Path $Port "hdd1\cache\$TitleId") | Out-Null
    }
    $usr = Join-Path $root 'PS3_GAME\USRDIR'

    # ------------------------------------------------------------ 3. decrypt
    Step 3 "Decrypting the game program files"
    New-Item -ItemType Directory -Force -Path (Join-Path $Port 'game') | Out-Null
    $need = $false
    foreach ($n in $Sha1.Keys) { $p = Join-Path $Port "game\$n"; if (-not (Test-Path $p) -or (Sha1Of $p) -ne $Sha1[$n]) { $need = $true } }
    if ($need) {
        $kv = Join-Path $Port 'tools\key_vault.cpp'
        if (-not (Test-Path $kv)) {
            Info "Fetching the PS3 application keys from RPCS3's public source code..."
            try { Invoke-WebRequest -UseBasicParsing -Uri 'https://raw.githubusercontent.com/RPCS3/rpcs3/master/rpcs3/Crypto/key_vault.cpp' -OutFile $kv }
            catch { Fail "Could not download key_vault.cpp from github.com (no internet?)." }
        }
        & $py tools\unself.py --keys $kv --out game "$usr\EBOOT.BIN" "$usr\game.self" | Out-Host
        if ($LASTEXITCODE -ne 0) { Fail "Decrypting EBOOT.BIN / game.self failed." }
        foreach ($n in $Sha1.Keys) {
            if ((Sha1Of (Join-Path $Port "game\$n")) -ne $Sha1[$n]) {
                Fail "game\$n is not the expected version. The port supports the unpatched US disc ($TitleId v1.00); a game update or another release won't match."
            }
        }
    }
    Info "EBOOT.elf and game.elf: OK ($TitleId v1.00)"

    # ------------------------------------------------------------ 4. game code
    Step 4 "Generating the game code from your copy"
    $stampFile = Join-Path $Port 'recompiled_game\regen_stamp.txt'
    $stamp = Get-RegenStamp
    $oldStamp = if (Test-Path -LiteralPath $stampFile) { (Get-Content -LiteralPath $stampFile -TotalCount 1) } else { '' }
    $have = (Test-Path (Join-Path $Port 'recompiled_game\ppu_recomp.h')) -and (Test-Path (Join-Path $Port 'project\spu\pm_wwsjob\spu_recomp.c'))
    if (-not $have -or $env:RFOM_REGEN -or "$oldStamp".Trim() -ne $stamp) {
        if ($have) { Info "This version changes how the game code is made: regenerating it (a few minutes)." }
        else { Info "This takes a few minutes." }
        & $py tools\rfom_regen.py --eboot game\EBOOT.elf --game game\game.elf | Out-Host
        if ($LASTEXITCODE -ne 0) { Fail "Generating the game code failed (see the details)." }
        [IO.File]::WriteAllText($stampFile, $stamp)
    } else { Info "Already generated for this version." }

    # ------------------------------------------------------------ 5. build
    Step 5 "Building the game (about $(Get-BuildEstimate) the first time)"
    $ffd = Join-Path $Port 'tools\ffmpeg_bin'
    if (-not (Test-Path (Join-Path $ffd 'avcodec-61.dll'))) {
        Info "Fetching FFmpeg 7.1.1 (for the game's videos)..."
        $zip = Join-Path $env:TEMP 'rfom_ffmpeg.zip'
        try { Invoke-WebRequest -UseBasicParsing -Uri 'https://github.com/GyanD/codexffmpeg/releases/download/7.1.1/ffmpeg-7.1.1-full_build-shared.zip' -OutFile $zip }
        catch { Fail "Could not download FFmpeg from github.com." }
        $tmp = Join-Path $env:TEMP 'rfom_ffmpeg'; if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }
        Expand-Archive -LiteralPath $zip -DestinationPath $tmp
        New-Item -ItemType Directory -Force -Path $ffd | Out-Null
        Get-ChildItem $tmp -Recurse -Include 'avcodec-61.dll', 'avutil-59.dll', 'swresample-5.dll' | Copy-Item -Destination $ffd
        if (-not (Test-Path (Join-Path $ffd 'avcodec-61.dll'))) { Fail "The FFmpeg download did not contain avcodec-61.dll." }
    }
    Info "Compiling. The progress bar follows the build; it can sit still on big files for a while."
    & cmd /c "`"$Port\build.bat`" nopause"
    if ($LASTEXITCODE -ne 0) { Fail "The build failed - see logs\build.log and logs\build_game.log." }
    if (-not (Test-Path (Join-Path $Port 'build\ResistanceFoM.exe')) -or -not (Test-Path (Join-Path $Port 'build_game\ResistanceFoMGame.exe'))) {
        Fail "The build finished but the game programs are missing - see logs\build.log and logs\build_game.log."
    }

    Write-Host ""
    Write-Host "SETUP COMPLETE. Start the game with Launcher.exe." -ForegroundColor Green
    Remove-Item -LiteralPath (Join-Path $Port 'update_pending.txt') -Force -ErrorAction SilentlyContinue
    if ($Worker) { Write-Host "@@DONE" }
    try { Stop-Transcript | Out-Null } catch {}
    if (-not $Worker) {
        Start-Process (Join-Path $Port 'Launcher.exe')
        Read-Host "Press Enter to close"
    }
    exit 0
}

if ($Worker -or $Console) {
    # Anything that slips through the step checks ends the run with a message, not a hang.
    trap {
        Write-Host ""
        if ($Worker) { Write-Host "@@FAIL Setup hit an unexpected error: $_" ; exit 1 }
        Write-Host "SETUP STOPPED with an unexpected error: $_" -ForegroundColor Red
        Write-Host "The details are in logs\setup.log."; try { Stop-Transcript | Out-Null } catch {}
        Read-Host "Press Enter to close"; exit 1
    }
    if ($Worker) { try { [Console]::OutputEncoding = [Text.Encoding]::UTF8 } catch {} }
    if ($ApplyUpdate) { Apply-Update }
    Run-Setup
}

# =====================================================================
# The setup window
# =====================================================================
try {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing -ErrorAction Stop
} catch {
    # no Windows Forms (very unusual): fall back to the console version
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File $ScriptPath -Console
    exit $LASTEXITCODE
}
try {
    Add-Type -Namespace RfomSetup -Name Native -MemberDefinition @'
[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
[DllImport("dwmapi.dll")] public static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);
[DllImport("user32.dll")] public static extern bool AllowSetForegroundWindow(int pid);
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hwnd, int cmd);
'@ -ErrorAction Stop
    [void][RfomSetup.Native]::SetProcessDPIAware()
} catch {}
# The worker's output is read on background threads; a small compiled helper
# queues it for the window (PowerShell's own events don't run while a window is open).
try {
    Add-Type -ErrorAction Stop -TypeDefinition @'
namespace RfomSetup {
    public static class Pump {
        public static void Attach(System.Diagnostics.Process p, System.Collections.Concurrent.ConcurrentQueue<string> q) {
            p.OutputDataReceived += delegate(object s, System.Diagnostics.DataReceivedEventArgs e) { if (e.Data != null) q.Enqueue(e.Data); };
            p.ErrorDataReceived  += delegate(object s, System.Diagnostics.DataReceivedEventArgs e) { if (e.Data != null) q.Enqueue(e.Data); };
        }
    }
    // The normal Windows "Select folder" dialog (the Explorer-style one, where
    // you click a folder and press Select Folder). .NET Framework only has the
    // old tree dialog, so this talks to the shell's file dialog directly.
    [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("DC1C5A9C-E88A-4dde-A5A1-60F82A20AEF7")]
    class FileOpenDialogCo { }
    [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE"),
     System.Runtime.InteropServices.InterfaceType(System.Runtime.InteropServices.ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellItem {
        void BindToHandler(System.IntPtr pbc, ref System.Guid bhid, ref System.Guid riid, out System.IntPtr ppv);
        void GetParent(out IShellItem ppsi);
        void GetDisplayName(uint sigdn, [System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] out string name);
        void GetAttributes(uint mask, out uint attrs);
        void Compare(IShellItem psi, uint hint, out int order);
    }
    [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("42f85136-db7e-439c-85f1-e4075d135fc8"),
     System.Runtime.InteropServices.InterfaceType(System.Runtime.InteropServices.ComInterfaceType.InterfaceIsIUnknown)]
    interface IFileDialog {
        [System.Runtime.InteropServices.PreserveSig] int Show(System.IntPtr parent);
        void SetFileTypes(uint c, System.IntPtr specs);
        void SetFileTypeIndex(uint i);
        void GetFileTypeIndex(out uint i);
        void Advise(System.IntPtr sink, out uint cookie);
        void Unadvise(uint cookie);
        void SetOptions(uint fos);
        void GetOptions(out uint fos);
        void SetDefaultFolder(IShellItem psi);
        void SetFolder(IShellItem psi);
        void GetFolder(out IShellItem psi);
        void GetCurrentSelection(out IShellItem psi);
        void SetFileName([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string name);
        void GetFileName([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] out string name);
        void SetTitle([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string title);
        void SetOkButtonLabel([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string text);
        void SetFileNameLabel([System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.LPWStr)] string label);
        void GetResult(out IShellItem psi);
    }
    public static class FolderPicker {
        // null when cancelled or when the dialog isn't available
        public static string Pick(System.IntPtr owner, string title) {
            try {
                IFileDialog d = (IFileDialog)new FileOpenDialogCo();
                uint o; d.GetOptions(out o);
                d.SetOptions(o | 0x20 | 0x40);   // FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM
                d.SetTitle(title);
                if (d.Show(owner) != 0) return null;
                IShellItem it; d.GetResult(out it);
                string path; it.GetDisplayName(0x80058000, out path);   // SIGDN_FILESYSPATH
                return path;
            } catch { return null; }
        }
    }
}
'@
} catch {
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File $ScriptPath -Console
    exit $LASTEXITCODE
}
[System.Windows.Forms.Application]::EnableVisualStyles()

$g = [System.Drawing.Graphics]::FromHwnd([IntPtr]::Zero); $S = $g.DpiX / 96.0; $g.Dispose()
function px([double]$v) { return [int][Math]::Round($v * $S) }

$cBg    = [System.Drawing.Color]::FromArgb(24, 25, 28)
$cPanel = [System.Drawing.Color]::FromArgb(32, 34, 38)
$cText  = [System.Drawing.Color]::FromArgb(232, 233, 235)
$cDim   = [System.Drawing.Color]::FromArgb(150, 154, 160)
$cGood  = [System.Drawing.Color]::FromArgb(120, 200, 130)
$cBad   = [System.Drawing.Color]::FromArgb(235, 110, 100)
$cAccent = [System.Drawing.Color]::FromArgb(200, 60, 50)
$fBody  = New-Object System.Drawing.Font('Segoe UI', 10)
$fBold  = New-Object System.Drawing.Font('Segoe UI Semibold', 10)
$fTitle = New-Object System.Drawing.Font('Segoe UI Semibold', 16)
$fMono  = New-Object System.Drawing.Font('Consolas', 9)

$form = New-Object System.Windows.Forms.Form
$form.Text = 'Resistance: Fall of Man - PC port setup by Psyykosis'
$form.AutoScaleMode = 'None'
$form.ClientSize = New-Object System.Drawing.Size((px 760), (px 600))
$form.FormBorderStyle = 'FixedSingle'; $form.MaximizeBox = $false
$form.StartPosition = 'CenterScreen'
$form.BackColor = $cBg; $form.ForeColor = $cText; $form.Font = $fBody
$ico = Join-Path $Port 'project\launcher.ico'
if (Test-Path $ico) { try { $form.Icon = New-Object System.Drawing.Icon($ico) } catch {} }

function New-Label($text, $x, $y, $w, $h, $font = $fBody, $color = $cText) {
    $l = New-Object System.Windows.Forms.Label
    $l.Text = $text; $l.Font = $font; $l.ForeColor = $color; $l.BackColor = [System.Drawing.Color]::Transparent
    $l.Location = New-Object System.Drawing.Point((px $x), (px $y)); $l.Size = New-Object System.Drawing.Size((px $w), (px $h))
    $l.AutoEllipsis = $true
    return $l
}
function New-Button($text, $x, $y, $w, $primary = $false) {
    $b = New-Object System.Windows.Forms.Button
    $b.Text = $text; $b.FlatStyle = 'Flat'; $b.Font = $fBold
    $b.FlatAppearance.BorderColor = if ($primary) { $cAccent } else { [System.Drawing.Color]::FromArgb(70, 74, 80) }
    $b.BackColor = if ($primary) { $cAccent } else { $cPanel }
    $b.ForeColor = $cText
    $b.Location = New-Object System.Drawing.Point((px $x), (px $y)); $b.Size = New-Object System.Drawing.Size((px $w), (px 34))
    $b.Cursor = [System.Windows.Forms.Cursors]::Hand
    return $b
}

$form.Controls.Add((New-Label 'Resistance: Fall of Man - PC port setup' 24 18 520 36 $fTitle))
$btnUpdate = New-Button 'Update' 556 18 180 $true
$btnUpdate.Visible = $false
$form.Controls.Add($btnUpdate)
$script:upd = $null; $script:updCheck = $null; $script:updating = $false
$form.Controls.Add((New-Label ("This builds the game on your PC from your own copy. Nothing from the game is downloaded. " +
    "The first time takes about $(Get-BuildEstimate) on this PC, plus installing the build tools if you don't have them.") 24 58 712 44 $fBody $cDim))

# --- your game
$form.Controls.Add((New-Label 'YOUR COPY OF THE GAME' 24 112 400 22 $fBold $cDim))
$lblGame = New-Label 'Looking for your game...' 24 136 712 22 $fBody $cText
$lblGameNote = New-Label '' 24 158 712 40 $fBody $cDim
$btnPick = New-Button 'Pick your game folder...' 24 200 220
$form.Controls.AddRange(@($lblGame, $lblGameNote, $btnPick))

# --- steps
$form.Controls.Add((New-Label 'STEPS' 24 254 400 22 $fBold $cDim))
$stepNames = @('Build tools (Visual Studio Build Tools, LLVM, CMake, Ninja, Python)', 'Your copy of the game',
               "Decrypting the game's two program files", 'Generating the game code from your copy', 'Building the game')
$stepIcon = @(); $stepText = @(); $stepState = @(0, 0, 0, 0, 0)   # 0 waiting, 1 running, 2 done, 3 failed
for ($i = 0; $i -lt 5; $i++) {
    $y = 278 + $i * 26
    $ic = New-Label ([string][char]0x25CB) 24 $y 24 24 $fBold $cDim
    $tx = New-Label $stepNames[$i] 48 $y 690 24 $fBody $cDim
    $form.Controls.Add($ic); $form.Controls.Add($tx); $stepIcon += $ic; $stepText += $tx
}

$bar = New-Object System.Windows.Forms.ProgressBar
$bar.Location = New-Object System.Drawing.Point((px 24), (px 418)); $bar.Size = New-Object System.Drawing.Size((px 712), (px 10))
$bar.Style = 'Continuous'; $bar.Minimum = 0; $bar.Maximum = 1000
$lblStatus = New-Label 'Pick your game, then press Start setup.' 24 434 712 40 $fBody $cDim
$form.Controls.AddRange(@($bar, $lblStatus))

$log = New-Object System.Windows.Forms.TextBox
$log.Multiline = $true; $log.ReadOnly = $true; $log.ScrollBars = 'Vertical'; $log.WordWrap = $false
$log.BackColor = [System.Drawing.Color]::FromArgb(14, 15, 17); $log.ForeColor = [System.Drawing.Color]::FromArgb(190, 194, 200)
$log.Font = $fMono; $log.BorderStyle = 'None'; $log.Visible = $false
$log.Location = New-Object System.Drawing.Point((px 24), (px 476)); $log.Size = New-Object System.Drawing.Size((px 712), (px 60))
$form.Controls.Add($log)

$btnDetails = New-Button 'Show details' 24 548 140
$btnLogs = New-Button 'Open logs folder' 172 548 160
$btnStart = New-Button 'Start setup' 556 548 180 $true
$form.Controls.AddRange(@($btnDetails, $btnLogs, $btnStart))

$script:game = $null; $script:proc = $null; $script:queue = $null; $script:cur = 0
$script:finished = $false; $script:failed = $false; $script:buildPart = 0
$script:logLines = New-Object System.Collections.Generic.List[string]

function Set-Game($r) {
    $script:game = $null
    if ($r -and $r.Ok) {
        $script:game = $r
        $lblGame.ForeColor = $cGood
        switch ($r.Kind) {
            'iso'    { $lblGame.Text = "$([char]0x2713)  $($r.Root)"; $lblGameNote.Text = 'An .iso gets copied out once into this folder (about 16 GB).' }
            'legacy' { $lblGame.Text = "$([char]0x2713)  gamefiles\ (copied in by an earlier setup)"; $lblGameNote.Text = 'Already set up. Pick a different copy only if you want to change it.' }
            default  {
                $lblGame.Text = "$([char]0x2713)  $($r.Root)"
                $how = if ($r.From -eq 'RPCS3') { 'Found through RPCS3. ' } elseif ($r.From -eq 'nearby') { 'Found next to this folder. ' } else { '' }
                $lblGameNote.Text = $how + "It's used where it is; nothing is copied or changed there."
            }
        }
    } else {
        $lblGame.ForeColor = if ($r) { $cBad } else { $cText }
        $lblGame.Text = if ($r) { $r.Why } else { 'Not found yet - pick your game folder or .iso below.' }
        $lblGameNote.Text = "Pick the folder your Resistance: Fall of Man ($TitleId, US) game is in - the same kind RPCS3 uses. If you have a decrypted .iso, pick the folder the .iso is in."
    }
    $btnStart.Enabled = [bool]$script:game -and -not $script:proc
    Set-GameIcon $r
}

# The window icon: the game's own PS3 logo, made from the player's copy as soon
# as it is found (the same icon the build gives the launcher and the game).
function Set-GameIcon($r) {
    if (-not $r -or -not $r.Ok -or $r.Kind -eq 'iso') { return }
    $ps3game = Join-Path $r.Root 'PS3_GAME'
    $out = Join-Path $Port 'build\launcher_game.ico'
    try {
        New-Item -ItemType Directory -Force -Path (Join-Path $Port 'build') | Out-Null
        & (Join-Path $Port 'tools\make_icon.ps1') $ps3game $out | Out-Null
        if (Test-Path -LiteralPath $out) { $form.Icon = New-Object System.Drawing.Icon($out) }
    } catch {}
}

function Set-StepState($i, $st) {
    $stepState[$i] = $st
    $glyph = @([char]0x25CB, [char]0x25B6, [char]0x2713, [char]0x2715)[$st]
    $col = @($cDim, $cText, $cGood, $cBad)[$st]
    $stepIcon[$i].Text = [string]$glyph; $stepIcon[$i].ForeColor = $col
    $stepText[$i].ForeColor = if ($st -eq 0) { $cDim } else { $cText }
}

function Add-Log([string]$line) {
    $script:logLines.Add($line)
    if ($log.Visible) { $log.AppendText($line + "`r`n") }
}

# Pick the folder the game is in: the dump folder (or any folder around it, or
# PS3_GAME / USRDIR), or the folder an .iso is sitting in. Resolve-GameSource
# finds the game inside it either way.
$btnPick.Add_Click({
    if ($script:proc) { return }
    $p = [RfomSetup.FolderPicker]::Pick($form.Handle, 'Pick the folder your game is in (or the folder your .iso is in)')
    if ($p -eq $null) {
        # fallback: the old Windows folder tree
        $d = New-Object System.Windows.Forms.FolderBrowserDialog
        $d.Description = 'Pick the folder your game is in (or the folder your .iso is in)'
        if ($d.ShowDialog($form) -ne 'OK') { return }
        $p = $d.SelectedPath
    }
    if ($p) { Set-Game (Resolve-GameSource $p) }
})
$btnLogs.Add_Click({ Start-Process explorer.exe (Join-Path $Port 'logs') })
$btnDetails.Add_Click({
    if ($log.Visible) {
        $log.Visible = $false; $btnDetails.Text = 'Show details'
        $form.ClientSize = New-Object System.Drawing.Size((px 760), (px 600))
        foreach ($b in @($btnDetails, $btnLogs, $btnStart)) { $b.Top = px 548 }
    } else {
        $log.Visible = $true; $btnDetails.Text = 'Hide details'
        $form.ClientSize = New-Object System.Drawing.Size((px 760), (px 820))
        $log.Height = px 280
        foreach ($b in @($btnDetails, $btnLogs, $btnStart)) { $b.Top = px 768 }
        $log.Text = ($script:logLines -join "`r`n"); $log.SelectionStart = $log.TextLength; $log.ScrollToCaret()
    }
})

function Start-Worker([switch]$ForUpdate) {
    $script:failed = $false; $script:finished = $false; $script:cur = 0; $script:buildPart = -1
    $script:updating = [bool]$ForUpdate
    for ($i = 0; $i -lt 5; $i++) { Set-StepState $i 0 }
    $bar.Value = 0; $lblStatus.ForeColor = $cDim; $lblStatus.Text = 'Starting...'
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
    if ($ForUpdate) {
        $psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$ScriptPath`" -Worker -ApplyUpdate"
        $bar.Style = 'Marquee'; $bar.MarqueeAnimationSpeed = 30
    } else {
    $bar.Style = 'Continuous'
    $gd = if ($script:game.Kind -eq 'legacy') { '' } else { $script:game.Root }
    # a trailing backslash would escape the closing quote on the command line
    if ($gd) { $gd = $gd.TrimEnd('\'); if ($gd -match '^[A-Za-z]:$') { $gd += '\.' } }
    $psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$ScriptPath`" -Worker" + $(if ($gd) { " -GameDir `"$gd`"" } else { '' })
    }
    $psi.WorkingDirectory = $Port
    $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = [Text.Encoding]::UTF8; $psi.StandardErrorEncoding = [Text.Encoding]::UTF8
    $script:queue = New-Object 'System.Collections.Concurrent.ConcurrentQueue[string]'
    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi; $p.EnableRaisingEvents = $true
    [RfomSetup.Pump]::Attach($p, $script:queue)
    [void]$p.Start(); $p.BeginOutputReadLine(); $p.BeginErrorReadLine()
    $script:proc = $p
    # not Enabled=false: disabled flat buttons draw near-black text on the dark background
    $btnStart.Enabled = $false; $btnPick.ForeColor = $cDim; $btnPick.Cursor = [System.Windows.Forms.Cursors]::Default
    $btnStart.Text = 'Working...'; $btnUpdate.Enabled = $false
}

function Handle-Line([string]$line) {
    if ($line -match '^@@STEP (\d)') {
        $n = [int]$Matches[1] - 1
        for ($i = 0; $i -lt $n; $i++) { if ($stepState[$i] -ne 2) { Set-StepState $i 2 } }
        Set-StepState $n 1; $script:cur = $n
        $bar.Value = [Math]::Min(1000, $n * 60)
        return
    }
    if ($line -match '^@@INFO (.*)') {
        Add-Log ('   ' + $Matches[1])
        if ($script:cur -ne 4 -or $script:buildPart -lt 0) { $lblStatus.ForeColor = $cDim; $lblStatus.Text = $Matches[1] }
        return
    }
    if ($line -match '^@@FAIL (.*)') {
        $script:failed = $true
        Set-StepState $script:cur 3
        $lblStatus.ForeColor = $cBad; $lblStatus.Text = $Matches[1]
        return
    }
    if ($line -eq '@@UPDATED') {
        # the new files are in place, this script included: start the new setup,
        # which goes straight on to rebuild what changed
        try { [void][RfomSetup.Native]::AllowSetForegroundWindow(-1) } catch {}   # ASFW_ANY: the new window may come to the front
        # NOT Start-Process -WindowStyle Hidden: Windows applies that to the first window the
        # new process shows, which is the setup window itself, so it ran invisibly.
        # -WindowStyle Hidden as a PowerShell argument only hides PowerShell's own console.
        Start-Process "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" `
            -ArgumentList "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$ScriptPath`" -AutoStart" -WorkingDirectory $Port
        $script:finished = $true; $script:proc = $null
        $form.Close()
        return
    }
    if ($line -eq '@@DONE') {
        for ($i = 0; $i -lt 5; $i++) { Set-StepState $i 2 }
        $script:finished = $true; $bar.Value = 1000
        $lblStatus.ForeColor = $cGood; $lblStatus.Text = 'All done. Press Play - the launcher has your settings and key bindings.'
        return
    }
    Add-Log $line
    # the build: "[123/4567] Building C object ..." from ninja, two builds (front end, then game)
    if ($script:cur -eq 4) {
        if ($line -match 'Building front end') { $script:buildPart = 0; $lblStatus.Text = 'Building the front end...'; return }
        if ($line -match 'Building game') { $script:buildPart = 1; $lblStatus.Text = 'Building the game...'; return }
        if ($line -match '^\[(\d+)/(\d+)\]') {
            $a = [double]$Matches[1]; $b = [double]$Matches[2]
            if ($b -gt 0) {
                # front end ~45% of the build time, game ~55%; the step itself starts at 24%
                $frac = if ($script:buildPart -le 0) { 0.45 * $a / $b } else { 0.45 + 0.55 * $a / $b }
                $bar.Value = [int](240 + 760 * [Math]::Min(1.0, $frac))
                $what = if ($script:buildPart -le 0) { 'front end' } else { 'game' }
                $lblStatus.ForeColor = $cDim
                $lblStatus.Text = "Building the ${what}: $([int]$a) of $([int]$b) files ($([int](100 * $frac))% of the build)"
            }
            return
        }
    }
    # everything else (compiler output, installers) only goes in the details
}

$timer = New-Object System.Windows.Forms.Timer
$timer.Interval = 100
$timer.Add_Tick({
    if ($script:updCheck -and $script:updCheck.Handle.IsCompleted) {
        $res = $null
        try { $res = $script:updCheck.PS.EndInvoke($script:updCheck.Handle) | Select-Object -Last 1 } catch {}
        try { $script:updCheck.PS.Dispose() } catch {}
        $script:updCheck = $null
        if ($res -and $res.Tag) {
            $script:upd = $res
            $btnUpdate.Text = "Update to $($res.Tag)"; $btnUpdate.Visible = $true
            if ($Update -and -not $script:proc) { $btnUpdate.PerformClick() }
            elseif (-not $script:proc) { $lblStatus.ForeColor = $cText; $lblStatus.Text = "A newer version ($($res.Tag)) is out on GitHub. Press Update to get it." }
        } elseif ($Update -and -not $script:proc) {
            $lblStatus.ForeColor = $cDim; $lblStatus.Text = "No newer version found on GitHub - you're up to date."
        }
    }
    if (-not $script:queue) { return }
    $line = $null; $n = 0
    while ($n -lt 400 -and $script:queue.TryDequeue([ref]$line)) { Handle-Line $line; $n++ }
    if ($script:proc -and $script:proc.HasExited) {
        # let the output readers reach the end of the streams, then take the last lines
        try { $script:proc.WaitForExit() } catch {}
        while ($script:queue.TryDequeue([ref]$line)) { Handle-Line $line }
        $code = $script:proc.ExitCode
        $script:proc = $null
        $btnPick.ForeColor = $cText; $btnPick.Cursor = [System.Windows.Forms.Cursors]::Hand; $btnStart.Enabled = [bool]$script:game; $btnUpdate.Enabled = $true
        $bar.Style = 'Continuous'
        if ($script:updating) {
            $script:updating = $false; $btnStart.Text = 'Start setup'
            if (-not $script:failed) { $lblStatus.ForeColor = $cBad; $lblStatus.Text = "The update stopped (code $code). Show details says why; nothing was changed if it failed before 'Putting ... in place'." }
            return
        }
        if ($script:finished -and $code -eq 0) {
            $btnStart.Text = 'Play'
        } else {
            if (-not $script:failed) {
                Set-StepState $script:cur 3
                $lblStatus.ForeColor = $cBad; $lblStatus.Text = "Setup stopped (code $code). Show details or the logs folder say why."
            }
            $btnStart.Text = 'Try again'
            if (-not $log.Visible) { $btnDetails.PerformClick() }
        }
    }
})
$timer.Start()

$btnUpdate.Add_Click({
    if ($script:proc -or -not $script:upd) { return }
    # from the launcher's Update button the question was already asked there
    if ($Update) { $script:updAsked = $true }
    if ($script:updAsked) { Start-Worker -ForUpdate; return }
    $a = [System.Windows.Forms.MessageBox]::Show($form,
        "Update to $($script:upd.Tag)?`n`nSetup downloads it from GitHub, puts it in place (your settings, key bindings, saves and game stay as they are), then rebuilds what changed - usually a lot quicker than the first build.",
        'Update', 'YesNo', 'Question')
    if ($a -ne 'Yes') { return }
    Start-Worker -ForUpdate
})

$btnStart.Add_Click({
    if ($btnStart.Text -eq 'Play') {
        Start-Process (Join-Path $Port 'Launcher.exe') -WorkingDirectory $Port
        $form.Close(); return
    }
    if ($script:game) { Start-Worker }
})

$form.Add_FormClosing({
    param($s, $e)
    if ($script:proc -and -not $script:proc.HasExited) {
        $a = [System.Windows.Forms.MessageBox]::Show($form, "Setup is still running. Stop it?`n`nNothing breaks: run Setup again later and it carries on where it left off.",
            'Setup', 'YesNo', 'Warning')
        if ($a -ne 'Yes') { $e.Cancel = $true; return }
        & taskkill.exe /T /F /PID $script:proc.Id | Out-Null
    }
})

$form.Add_Shown({
    # dark title bar on Windows 10 20H1+ / 11
    try { $one = 1; [void][RfomSetup.Native]::DwmSetWindowAttribute($form.Handle, 20, [ref]$one, 4) } catch {}
    # Started from another program (the launcher's Update, or after an update): come to the front.
    # An older setup restarted us with a "hidden" start, which Windows applies to this window's
    # first show; showing it again here undoes that.
    try { [void][RfomSetup.Native]::ShowWindow($form.Handle, 5) } catch {}   # SW_SHOW
    $form.TopMost = $true; $form.Activate(); $form.TopMost = $false
    $form.Refresh()
    $r = Get-CurrentGame
    if (-not $r) { $r = Find-Rpcs3Game }
    if (-not $r) { $r = Find-NearbyGame }
    Set-Game $r
    if ((Test-Path (Join-Path $Port 'build\ResistanceFoM.exe')) -and (Test-Path (Join-Path $Port 'build_game\ResistanceFoMGame.exe')) -and $r) {
        $lblStatus.Text = 'The game is already built. Start setup again after updating the port (it skips what is done), or just play.'
    }
    if ($AutoStart -and $script:game) { Start-Worker; return }
    # check GitHub for a newer release in the background (the window stays responsive)
    if (Get-LocalVersion) {
        if ($Update) { $lblStatus.ForeColor = $cDim; $lblStatus.Text = 'Checking GitHub for the newest version...' }
        # a background PowerShell has none of this script's functions, so the check is spelled out here
        $chk = {
            param($cur, $repo)
            try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch {}
            function V([string]$t) { $t = "$t".Trim().TrimStart('v', 'V'); if ($t -notmatch '\.') { $t += '.0' }; try { return [version]$t } catch { return $null } }
            $c = V $cur
            if (-not $c) { return }
            $rel = Invoke-RestMethod -UseBasicParsing -TimeoutSec 15 -Headers @{ 'User-Agent' = 'RFoM-PC-port-setup' } -Uri "https://api.github.com/repos/$repo/releases/latest"
            $n = V $rel.tag_name
            if ($n -and $n -gt $c) { [pscustomobject]@{ Tag = [string]$rel.tag_name } }
        }
        $ps = [PowerShell]::Create()
        [void]$ps.AddScript($chk.ToString())
        [void]$ps.AddArgument((Get-LocalVersion)); [void]$ps.AddArgument($Repo)
        $script:updCheck = @{ PS = $ps; Handle = $ps.BeginInvoke() }
    }
})

[void]$form.ShowDialog()
$timer.Stop()
