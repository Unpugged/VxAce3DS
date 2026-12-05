# Generates the runtime's test images in runtime\romfs\Graphics (no game assets needed).
Add-Type -AssemblyName System.Drawing
$root = Join-Path $PSScriptRoot "..\romfs\Graphics"
function New-Dir($p) { New-Item -ItemType Directory -Force $p | Out-Null; $p }

# 544x416 background: gradient, grid, red top-left, blue bottom-right, an arrow pointing up.
$bmp = New-Object Drawing.Bitmap 544, 416
$g = [Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = 'AntiAlias'
$brush = New-Object Drawing.Drawing2D.LinearGradientBrush (New-Object Drawing.Rectangle 0, 0, 544, 416), ([Drawing.Color]::FromArgb(30, 40, 90)), ([Drawing.Color]::FromArgb(20, 110, 80)), 90
$g.FillRectangle($brush, 0, 0, 544, 416)
$pen = New-Object Drawing.Pen ([Drawing.Color]::FromArgb(70, 255, 255, 255)), 1
for ($x = 0; $x -le 544; $x += 32) { $g.DrawLine($pen, $x, 0, $x, 416) }
for ($y = 0; $y -le 416; $y += 32) { $g.DrawLine($pen, 0, $y, 544, $y) }
$g.FillRectangle([Drawing.Brushes]::Red, 0, 0, 64, 64)
$g.FillRectangle([Drawing.Brushes]::DodgerBlue, 480, 352, 64, 64)
$arrow = [Drawing.Point[]]@((New-Object Drawing.Point 272, 60), (New-Object Drawing.Point 312, 120), (New-Object Drawing.Point 288, 120), (New-Object Drawing.Point 288, 200), (New-Object Drawing.Point 256, 200), (New-Object Drawing.Point 256, 120), (New-Object Drawing.Point 232, 120))
$g.FillPolygon([Drawing.Brushes]::White, $arrow)
$g.DrawString("TOP", (New-Object Drawing.Font "Arial", 20, ([Drawing.FontStyle]::Bold)), [Drawing.Brushes]::White, 245, 20)
$g.Dispose()
$bmp.Save((Join-Path (New-Dir "$root\Titles1") "TestBack.png"), [Drawing.Imaging.ImageFormat]::Png)

# 96x128 "character sheet": 4 columns x 4 rows of 24x32 frames, transparent background.
$bmp = New-Object Drawing.Bitmap 96, 128, ([Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = 'AntiAlias'
$colors = 'Gold', 'Tomato', 'LimeGreen', 'Violet'
for ($row = 0; $row -lt 4; $row++) {
  for ($col = 0; $col -lt 4; $col++) {
    $c = [Drawing.Color]::FromName($colors[$col])
    $x = $col * 24; $y = $row * 32
    $g.FillEllipse((New-Object Drawing.SolidBrush $c), $x + 4, $y + 2, 16, 16)                      # head
    $g.FillRectangle((New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(180, $c))), $x + 6, $y + 18, 12, 10)
    $g.FillRectangle([Drawing.Brushes]::Black, $x + 6 + $row * 2, $y + 8, 3, 3)                       # eye moves per row
  }
}
$g.Dispose()
$bmp.Save((Join-Path (New-Dir "$root\Characters") "TestChar.png"), [Drawing.Imaging.ImageFormat]::Png)

# 1200x120 strip with numbered blocks: crosses the 512px texture tile boundaries.
$bmp = New-Object Drawing.Bitmap 1200, 120
$g = [Drawing.Graphics]::FromImage($bmp)
$font = New-Object Drawing.Font "Arial", 28, ([Drawing.FontStyle]::Bold)
for ($i = 0; $i -lt 12; $i++) {
  $c = if ($i % 2) { [Drawing.Color]::FromArgb(200, 120, 40) } else { [Drawing.Color]::FromArgb(60, 60, 60) }
  $g.FillRectangle((New-Object Drawing.SolidBrush $c), $i * 100, 0, 100, 120)
  $g.DrawString("$i", $font, [Drawing.Brushes]::White, $i * 100 + 30, 35)
}
$g.FillRectangle([Drawing.Brushes]::Cyan, 510, 0, 4, 120)   # marks the 512px seam
$g.Dispose()
$bmp.Save((Join-Path (New-Dir "$root\Pictures") "Wide.png"), [Drawing.Imaging.ImageFormat]::Png)

Get-ChildItem $root -Recurse -File | ForEach-Object { "{0}  {1:N0} bytes" -f $_.FullName.Substring((Resolve-Path $root).Path.Length), $_.Length }
