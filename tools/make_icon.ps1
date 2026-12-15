# Makes the launcher icon from the player's own game files (PS3_GAME\PIC1.PNG,
# the PS3 background art): a square crop around the helmet, saved as a
# multi-size .ico. Nothing from the game is shipped in the repo.
# Usage: make_icon.ps1 <PS3_GAME folder> <output .ico>
param([string]$GameDir, [string]$Out)
$ErrorActionPreference = 'Stop'
# Setup's gamepath.txt (the game folder, used where it is) wins over the folder passed in
$gp = Join-Path (Split-Path -Parent $PSScriptRoot) 'gamepath.txt'
if (Test-Path -LiteralPath $gp) { $g = (Get-Content -LiteralPath $gp -TotalCount 1); if ($g) { $GameDir = Join-Path $g.Trim() 'PS3_GAME' } }
Add-Type -AssemblyName System.Drawing
$src = Join-Path $GameDir 'PIC1.PNG'
if (-not (Test-Path $src)) { Write-Host "make_icon: no $src"; exit 1 }
$img = [System.Drawing.Image]::FromFile($src)
try {
    # helmet centre and crop size, as fractions of the 1920x1080 art
    $cx = [int]($img.Width * 1085 / 1920); $cy = [int]($img.Height * 495 / 1080)
    $s  = [int]($img.Height * 600 / 1080)
    $rect = New-Object System.Drawing.Rectangle ([int]($cx - $s / 2)), ([int]($cy - $s / 2)), $s, $s
    $sizes = 256, 128, 64, 48, 32, 24, 16
    $pngs = @()
    foreach ($n in $sizes) {
        $bmp = New-Object System.Drawing.Bitmap $n, $n
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $g.DrawImage($img, (New-Object System.Drawing.Rectangle 0, 0, $n, $n), $rect, [System.Drawing.GraphicsUnit]::Pixel)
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
