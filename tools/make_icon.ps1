# Makes the launcher / game window icon from the player's own game files
# (PS3_GAME\ICON0.PNG, the game's PS3 home-screen logo), centred in a square
# and saved as a multi-size .ico. Nothing from the game is shipped in the repo.
# Usage: make_icon.ps1 <PS3_GAME folder> <output .ico>
param([string]$GameDir, [string]$Out)
$ErrorActionPreference = 'Stop'
# No usable folder passed in: Setup's gamepath.txt (the game folder, used where it is)
if (-not $GameDir -or -not (Test-Path -LiteralPath (Join-Path $GameDir 'ICON0.PNG'))) {
    $gp = Join-Path (Split-Path -Parent $PSScriptRoot) 'gamepath.txt'
    if (Test-Path -LiteralPath $gp) { $g = (Get-Content -LiteralPath $gp -TotalCount 1); if ($g) { $GameDir = Join-Path $g.Trim() 'PS3_GAME' } }
}
Add-Type -AssemblyName System.Drawing
$src = Join-Path $GameDir 'ICON0.PNG'
if (-not (Test-Path -LiteralPath $src)) { Write-Host "make_icon: no $src"; exit 1 }
$img = [System.Drawing.Image]::FromFile($src)
try {
    $sizes = 256, 128, 64, 48, 32, 24, 16
    $pngs = @()
    foreach ($n in $sizes) {
        # the wide logo across the full width, centred top to bottom, transparent around it
        $h = [int][Math]::Round($n * $img.Height / $img.Width)
        $bmp = New-Object System.Drawing.Bitmap $n, $n
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.Clear([System.Drawing.Color]::Transparent)
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $g.DrawImage($img, (New-Object System.Drawing.Rectangle 0, ([int](($n - $h) / 2)), $n, $h))
        $g.Dispose()
        $ms = New-Object System.IO.MemoryStream
        $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
        $pngs += ,$ms.ToArray()
    }
} finally { $img.Dispose() }
$fs = [System.IO.File]::Create($Out); $w = New-Object System.IO.BinaryWriter $fs
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$off = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $n = $sizes[$i]; $b = if ($n -ge 256) { 0 } else { $n }
    $w.Write([byte]$b); $w.Write([byte]$b); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$pngs[$i].Length); $w.Write([uint32]$off)
    $off += $pngs[$i].Length
}
foreach ($p in $pngs) { $w.Write($p) }
$w.Close()
Write-Host "make_icon: $Out"
