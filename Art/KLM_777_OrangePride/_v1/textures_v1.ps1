# Tekent de beschildering van de KLM 777-300ER "OrangePride" (PH-BVA) als texturen voor SketchUp.
# Maten in meters: x = afstand van de neus, z = hoogte boven de grond (zijaanzicht).
Add-Type -AssemblyName System.Drawing
$Out = Join-Path $PSScriptRoot 'textures'
New-Item -ItemType Directory -Force $Out | Out-Null

$Orange = [System.Drawing.Color]::FromArgb(255, 255, 104, 12)
$Blue = [System.Drawing.Color]::FromArgb(255, 0, 155, 222)
$Dark = [System.Drawing.Color]::FromArgb(255, 18, 32, 92)
$Red = [System.Drawing.Color]::FromArgb(255, 200, 22, 46)
$Grey = [System.Drawing.Color]::FromArgb(255, 205, 209, 212)
$White = [System.Drawing.Color]::White

function New-Brush($c) { New-Object System.Drawing.SolidBrush $c }
function New-Canvas($w, $h, $back) {
	$script:Bmp = New-Object System.Drawing.Bitmap $w, $h
	$script:G = [System.Drawing.Graphics]::FromImage($script:Bmp)
	$G.SmoothingMode = 'AntiAlias'; $G.TextRenderingHint = 'AntiAliasGridFit'; $G.PixelOffsetMode = 'HighQuality'
	$G.Clear($back)
}
# Lineair door een tabel (x, waarde)
function Get-At($table, $x) {
	if ($x -le $table[0][0]) { return $table[0][1] }
	for ($i = 1; $i -lt $table.Count; $i++) {
		if ($x -le $table[$i][0]) {
			$a = $table[$i - 1]; $b = $table[$i]; $t = ($x - $a[0]) / ($b[0] - $a[0])
			$t = $t * $t * (3 - 2 * $t) * 0.5 + $t * 0.5
			return $a[1] + ($b[1] - $a[1]) * $t
		}
	}
	return $table[$table.Count - 1][1]
}
function Get-Bezier($p) {
	$r = @()
	for ($i = 0; $i -le 40; $i++) {
		$t = $i / 40.0; $u = 1 - $t
		$r += , @(($u * $u * $u * $p[0][0] + 3 * $u * $u * $t * $p[1][0] + 3 * $u * $t * $t * $p[2][0] + $t * $t * $t * $p[3][0]),
			($u * $u * $u * $p[0][1] + 3 * $u * $u * $t * $p[1][1] + 3 * $u * $t * $t * $p[2][1] + $t * $t * $t * $p[3][1]))
	}
	return , $r
}

$L = 73.2; $ZTop = 9.0; $ZBot = 2.0     # wat de zijtextuur laat zien
$W = 8192; $H = 1024
# onderrand van de donkerblauwe streep
$Belly = @(@(0, 4.15), @(1.2, 4.10), @(2.5, 4.05), @(4.25, 4.08), @(6.4, 4.25), @(8.5, 4.46), @(12.7, 5.01), @(15, 5.28), @(17, 5.42), @(20, 5.45), @(60, 5.42), @(64, 5.42), @(67, 5.50), @(70, 5.75), @(73.2, 6.18))
# dikte van donkerblauw / + wit / + rood boven die rand
$TDark = @(@(0, 0.06), @(1.5, 0.09), @(6, 0.13), @(18, 0.18), @(24, 0.28), @(28, 0.36), @(64, 0.38), @(73.2, 0.27))
$TWhite = @(@(0, 0.10), @(1.5, 0.14), @(6, 0.20), @(18, 0.27))
$TRed = @(@(0, 0.16), @(1.5, 0.22), @(6, 0.33), @(18, 0.46))

function Write-Logo($cx, $z0, $z1, $width, $brush, [bool]$mirrorX) {
	# KLM-letters tussen hoogte z0 en z1, midden op cx (in beeldmeters), met de kroon erboven
	$path = New-Object System.Drawing.Drawing2D.GraphicsPath
	$fam = New-Object System.Drawing.FontFamily 'Arial Black'
	$path.AddString('KLM', $fam, 0, 100, (New-Object System.Drawing.PointF 0, 0), [System.Drawing.StringFormat]::GenericTypographic)
	$b = $path.GetBounds()
	$px0 = & $script:PX ($cx - $width / 2); $px1 = & $script:PX ($cx + $width / 2); $py0 = & $script:PY $z1; $py1 = & $script:PY $z0
	$m = New-Object System.Drawing.Drawing2D.Matrix
	$m.Translate($px0, $py0); $m.Scale(($px1 - $px0) / $b.Width, ($py1 - $py0) / $b.Height); $m.Translate(-$b.X, -$b.Y)
	$path.Transform($m)
	$G.FillPath($brush, $path)
	# kroon: balk, vier bollen, kruis
	$lh = $z1 - $z0; $cw = $width * 0.50; $bar0 = $z1 + 0.08 * $lh; $bar1 = $z1 + 0.28 * $lh
	Add-Rect ($cx - $cw * 0.37) $bar0 ($cx + $cw * 0.37) $bar1 $brush
	$rad = $cw * 0.125
	foreach ($k in -0.375, -0.125, 0.125, 0.375) {
		$lift = if ([math]::Abs($k) -gt 0.2) { 0.62 } else { 0.72 }
		Add-Circle ($cx + $k * $cw) ($z1 + $lift * $lh) $rad $brush
	}
	Add-Rect ($cx - $cw * 0.022) ($z1 + 0.86 * $lh) ($cx + $cw * 0.022) ($z1 + 1.24 * $lh) $brush
	Add-Rect ($cx - $cw * 0.075) ($z1 + 1.03 * $lh) ($cx + $cw * 0.075) ($z1 + 1.12 * $lh) $brush
}
function Add-Rect($x0, $z0, $x1, $z1, $brush) {
	$a = & $script:PX $x0; $b = & $script:PX $x1; $c = & $script:PY $z1; $d = & $script:PY $z0
	$G.FillRectangle($brush, [single]$a, [single]$c, [single]($b - $a), [single]($d - $c))
}
function Add-Circle($x, $z, $r, $brush) {
	$rx = (& $script:PX ($x + $r)) - (& $script:PX $x); $ry = (& $script:PY $z) - (& $script:PY ($z + $r))
	$G.FillEllipse($brush, [single]((& $script:PX $x) - $rx), [single]((& $script:PY $z) - $ry), [single](2 * $rx), [single](2 * $ry))
}
function Add-Text($text, $x0, $z0, $capHeight, $width, $font, $style, $brush) {
	# tekst met linkerkant op x0 (beeldmeters), basislijn z0, vaste breedte
	$path = New-Object System.Drawing.Drawing2D.GraphicsPath
	$path.AddString($text, (New-Object System.Drawing.FontFamily $font), $style, 100, (New-Object System.Drawing.PointF 0, 0), [System.Drawing.StringFormat]::GenericTypographic)
	$b = $path.GetBounds()
	$cap = New-Object System.Drawing.Drawing2D.GraphicsPath
	$cap.AddString('H', (New-Object System.Drawing.FontFamily $font), $style, 100, (New-Object System.Drawing.PointF 0, 0), [System.Drawing.StringFormat]::GenericTypographic)
	$c = $cap.GetBounds()
	$m = New-Object System.Drawing.Drawing2D.Matrix
	$m.Translate((& $script:PX $x0), (& $script:PY ($z0 + $capHeight)))
	$m.Scale(((& $script:PX ($x0 + $width)) - (& $script:PX $x0)) / $b.Width, ((& $script:PY $z0) - (& $script:PY ($z0 + $capHeight))) / $c.Height)
	$m.Translate(-$b.X, -$c.Y)
	$path.Transform($m)
	$G.FillPath($brush, $path)
}
function Add-RoundRect($x0, $z0, $x1, $z1, $r, $brush, $pen) {
	$a = & $script:PX $x0; $b = & $script:PX $x1; $c = & $script:PY $z1; $d = & $script:PY $z0
	if ($b -lt $a) { $t = $a; $a = $b; $b = $t }
	$rx = [math]::Abs((& $script:PX ($x0 + $r)) - (& $script:PX $x0)) * 2; $ry = [math]::Abs((& $script:PY $z0) - (& $script:PY ($z0 + $r))) * 2
	$p = New-Object System.Drawing.Drawing2D.GraphicsPath
	$p.AddArc([single]$a, [single]$c, [single]$rx, [single]$ry, 180, 90); $p.AddArc([single]($b - $rx), [single]$c, [single]$rx, [single]$ry, 270, 90)
	$p.AddArc([single]($b - $rx), [single]($d - $ry), [single]$rx, [single]$ry, 0, 90); $p.AddArc([single]$a, [single]($d - $ry), [single]$rx, [single]$ry, 90, 90)
	$p.CloseFigure()
	if ($brush) { $G.FillPath($brush, $p) }
	if ($pen) { $G.DrawPath($pen, $p) }
}

foreach ($side in 'left', 'right') {
	# links = bakboord (neus links in beeld), rechts = stuurboord (neus rechts in beeld). Vx: x van de neus -> beeldmeters
	$left = $side -eq 'left'
	$script:PX = { param($v) $v * $W / $L }
	$script:PY = { param($v) ($ZTop - $v) * $H / ($ZTop - $ZBot) }
	function Vx($x) { if ($left) { $x } else { $L - $x } }
	function Pt($x, $z) { New-Object System.Drawing.PointF ([single](& $script:PX (Vx $x))), ([single](& $script:PY $z)) }
	New-Canvas $W $H $Grey

	$xs = 0..366 | ForEach-Object { $_ * 0.2 }
	# 1. lichtblauw boven de onderrand
	$pts = @(); foreach ($x in $xs) { $pts += Pt $x (Get-At $Belly $x) }; $pts += Pt $L 9.2; $pts += Pt 0 9.2
	$G.FillPolygon((New-Brush $Blue), [System.Drawing.PointF[]]$pts)
	# 2. donkerblauwe streep over de hele lengte
	$pts = @(); foreach ($x in $xs) { $pts += Pt $x (Get-At $Belly $x) }
	foreach ($x in ($xs | Sort-Object -Descending)) { $pts += Pt $x ((Get-At $Belly $x) + (Get-At $TDark $x)) }
	$G.FillPolygon((New-Brush $Dark), [System.Drawing.PointF[]]$pts)
	# 3. de vlag: van achter naar voren over elkaar, elk vlak loopt tot de neus
	$flag = @(
		@($Dark, @(@(35.5, 9.0), @(33.9, 8.35), @(31.2, 6.6), @(28.0, 5.81)), $TDark),
		@($White, @(@(34.2, 9.0), @(32.3, 8.2), @(29.9, 6.5), @(23.5, 5.73)), $TDark),
		@($Red, @(@(32.85, 9.0), @(30.9, 8.2), @(28.0, 6.5), @(19.5, 5.73)), $TWhite),
		@($Orange, @(@(31.2, 9.0), @(29.3, 8.2), @(25.5, 6.35), @(17.0, 5.89)), $TRed))
	foreach ($f in $flag) {
		$pts = @(); foreach ($q in (Get-Bezier $f[1])) { $pts += Pt $q[0] $q[1] }
		$end = $f[1][3][0]
		foreach ($x in ($xs | Where-Object { $_ -lt $end } | Sort-Object -Descending)) { $pts += Pt $x ((Get-At $Belly $x) + (Get-At $f[2] $x)) }
		$pts += Pt 0 9.2; $pts += Pt $f[1][0][0] 9.2
		$G.FillPolygon((New-Brush $f[0]), [System.Drawing.PointF[]]$pts)
	}
	# kin van de neus helemaal oranje
	$pts = @((Pt 0 2.0), (Pt 0 6), (Pt 1.15 6), (Pt 1.05 4.3), (Pt 0.9 2.0))
	$G.FillPolygon((New-Brush $Orange), [System.Drawing.PointF[]]$pts)

	# 4. ramen
	$frame = New-Brush ([System.Drawing.Color]::FromArgb(255, 196, 202, 208)); $glass = New-Brush ([System.Drawing.Color]::FromArgb(255, 34, 42, 52))
	foreach ($range in @(@(8.5, 15.7), @(18.4, 31.9), @(34.4, 45.5), @(48.0, 59.0))) {
		for ($x = $range[0]; $x -le $range[1]; $x += 0.533) {
			$k = [int][math]::Round($x / 0.533)
			if ($k % 13 -eq 5 -or ($k % 29 -eq 0)) { continue }   # hier en daar een dicht raam
			$v = Vx $x
			Add-RoundRect ($v - 0.16) 5.98 ($v + 0.16) 6.44 0.13 $frame $null
			Add-RoundRect ($v - 0.115) 6.03 ($v + 0.115) 6.39 0.10 $glass $null
		}
	}
	# 5. deuren
	foreach ($d in @(@(5.86, 7.10), @(16.45, 17.69), @(32.65, 33.75), @(46.15, 47.39), @(59.5, 60.74))) {
		$a = Vx $d[0]; $b = Vx $d[1]; if ($a -gt $b) { $t = $a; $a = $b; $b = $t }
		$pen = New-Object System.Drawing.Pen $White, 5
		Add-RoundRect $a 5.12 $b 7.18 0.16 $null $pen
		$m = ($a + $b) / 2
		Add-RoundRect ($m - 0.13) 6.05 ($m + 0.13) 6.45 0.10 $glass $null
		Add-Rect ($m - 0.25) 5.62 ($m + 0.25) 5.70 (New-Brush $White)
	}
	# vrachtluiken en panelen: dunne lijnen op de buik
	$thin = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 160, 165, 170)), 2
	foreach ($d in @(@(13.2, 15.9, 3.0, 4.6), @(52.2, 54.9, 3.2, 4.8), @(57.2, 58.1, 3.9, 4.8))) {
		$a = Vx $d[0]; $b = Vx $d[1]; if ($a -gt $b) { $t = $a; $a = $b; $b = $t }
		if (-not $left -or $d[0] -gt 55) { Add-RoundRect $a $d[2] $b $d[3] 0.12 $null $thin }
	}
	foreach ($x in 10.2, 18.6, 24.0, 46.0, 51.0, 56.0, 61.5, 66.0) {
		$G.DrawLine($thin, (Pt $x 2.0), (Pt $x ((Get-At $Belly $x) - 0.02)))
	}

	# 6. tekst
	$wb = New-Brush $White
	if ($left) { $c = 9.5; $t0 = 11.3 } else { $c = (Vx 14.25); $t0 = (Vx 12.4) }
	Write-Logo $c 6.60 7.36 3.2 $wb $false
	Add-Text 'Royal Dutch Airlines' $t0 6.74 0.36 4.45 'Segoe UI Semibold' 0 $wb
	$n0 = if ($left) { 11.9 } else { Vx 11.4 }
	Add-Text 'De Hoge Veluwe National Park' $n0 5.62 0.19 3.5 'Segoe UI Semibold' 0 $wb
	# registratie met vlaggetjes
	$order = if ($left) { @(54.2, 57.15, 58.2) } else { @((Vx 56.75), (Vx 57.85), (Vx 58.95)) }
	Add-Text 'PH-BVA' $order[0] 6.66 0.44 2.6 'Arial' 1 $wb
	$fx = $order[1]; Add-Rect $fx 6.94 ($fx + 0.75) 7.10 (New-Brush $Red); Add-Rect $fx 6.78 ($fx + 0.75) 6.94 $wb; Add-Rect $fx 6.62 ($fx + 0.75) 6.78 (New-Brush $Dark)
	$ex = $order[2]; Add-Rect $ex 6.62 ($ex + 0.75) 7.10 (New-Brush ([System.Drawing.Color]::FromArgb(255, 0, 51, 153)))
	for ($k = 0; $k -lt 12; $k++) { Add-Circle ($ex + 0.375 + 0.15 * [math]::Cos($k * [math]::PI / 6)) (6.86 + 0.15 * [math]::Sin($k * [math]::PI / 6)) 0.022 (New-Brush ([System.Drawing.Color]::FromArgb(255, 255, 204, 0))) }
	$fd = if ($left) { 54.0 } else { Vx 57.0 }
	Add-Text 'The Flying Dutchman' $fd 5.14 0.16 3.0 'Segoe UI' 0 (New-Brush $Dark)
	$bt = if ($left) { 61.6 } else { Vx 63.4 }
	Add-Text 'BOEING 777-300ER' $bt 6.62 0.15 1.8 'Arial' 3 (New-Brush $Dark)

	$Bmp.Save((Join-Path $Out "op_$side.png"), [System.Drawing.Imaging.ImageFormat]::Png)

	# kielvlak: x 59.5-73.7, z 7.8-18.6
	$fx0 = 59.5; $fx1 = 73.7; $fz0 = 7.8; $fz1 = 18.6
	$script:PX = { param($v) $v * 1024 / ($fx1 - $fx0) }
	$script:PY = { param($v) ($fz1 - $v) * 1024 / ($fz1 - $fz0) }
	New-Canvas 1024 1024 ([System.Drawing.Color]::FromArgb(255, 236, 238, 240))
	$cx = 67.4; $cv = if ($left) { $cx - $fx0 } else { $fx1 - $cx }
	Write-Logo $cv 10.45 11.76 5.35 (New-Brush $Blue) $false
	$pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 196, 200, 204)), 2
	$a = { param($x, $z) New-Object System.Drawing.PointF ([single](& $script:PX $(if ($left) { $x - $fx0 } else { $fx1 - $x }))), ([single](& $script:PY $z)) }
	$G.DrawLine($pen, (& $a 67.0 8.0), (& $a 68.15 10.3)); $G.DrawLine($pen, (& $a 70.2 14.0), (& $a 72.4 18.2))   # roer, niet door het logo
	$Bmp.Save((Join-Path $Out "fin_$side.png"), [System.Drawing.Imaging.ImageFormat]::Png)

	# motorgondel: x 25.4-31.4, z 0.9-5.2
	$nx0 = 25.4; $nx1 = 31.4; $nz0 = 0.9; $nz1 = 5.2
	$script:PX = { param($v) $v * 1024 / ($nx1 - $nx0) }
	$script:PY = { param($v) ($nz1 - $v) * 1024 / ($nz1 - $nz0) }
	New-Canvas 1024 1024 ([System.Drawing.Color]::FromArgb(255, 200, 204, 206))
	$cv = if ($left) { 28.4 - $nx0 } else { $nx1 - 28.4 }
	Write-Logo $cv 2.95 3.22 1.15 (New-Brush $Blue) $false
	$pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 150, 154, 158)), 3
	foreach ($x in 27.0, 29.6) { $q = if ($left) { $x - $nx0 } else { $nx1 - $x }; $G.DrawLine($pen, [single](& $script:PX $q), 0, [single](& $script:PX $q), 1024) }
	$Bmp.Save((Join-Path $Out "engine_$side.png"), [System.Drawing.Imaging.ImageFormat]::Png)
}

# vleugel van bovenaf: x 24-50 (naar rechts), y 0-33 (naar boven)
$script:PX = { param($v) ($v - 24) * 2048 / 26 }
$script:PY = { param($v) (33 - $v) * 2048 / 33 }
New-Canvas 2048 2048 ([System.Drawing.Color]::FromArgb(255, 178, 183, 188))
function Le($y) { 26.3 + ($y - 3.1) * 0.695 }
function Te($y) { if ($y -lt 10.5) { 38.9 + ($y - 3.1) * 0.135 } else { 39.9 + ($y - 10.5) * 0.407 } }
function At($y, $f) { New-Object System.Drawing.PointF ([single](& $script:PX ((Le $y) + ((Te $y) - (Le $y)) * $f))), ([single](& $script:PY $y)) }
$line = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 132, 137, 143)), 4
$panel = New-Brush ([System.Drawing.Color]::FromArgb(255, 166, 171, 176))
foreach ($q in @(@(4.4, 6.6, 0.70, 0.80), @(6.6, 8.8, 0.69, 0.80), @(11.6, 13.6, 0.62, 0.76), @(13.6, 15.6, 0.62, 0.76), @(15.6, 17.6, 0.61, 0.75), @(17.6, 19.6, 0.60, 0.75), @(19.6, 21.6, 0.60, 0.75))) {
	$pg = [System.Drawing.PointF[]]@((At $q[0] $q[2]), (At $q[1] $q[2]), (At $q[1] $q[3]), (At $q[0] $q[3]))
	$G.FillPolygon($panel, $pg); $G.DrawPolygon($line, $pg)
}
foreach ($q in @(@(3.4, 9.2, 0.80), @(9.2, 11.2, 0.80), @(11.2, 22.4, 0.77), @(23.2, 29.6, 0.74))) {
	$G.DrawLines($line, [System.Drawing.PointF[]]@((At $q[0] 1.0), (At $q[0] $q[2]), (At $q[1] $q[2]), (At $q[1] 1.0)))
}
foreach ($q in @(@(4.2, 8.6), @(11.0, 15.0), @(15.0, 19.0), @(19.0, 23.0), @(23.0, 27.0), @(27.0, 30.2))) {
	$G.DrawLines($line, [System.Drawing.PointF[]]@((At $q[0] 0.0), (At $q[0] 0.13), (At $q[1] 0.13), (At $q[1] 0.0)))
}
$walk = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 60, 63, 67)), 3
$G.DrawLines($walk, [System.Drawing.PointF[]]@((At 3.6 0.2), (At 24.0 0.2), (At 24.0 0.58), (At 3.6 0.64)))
$Bmp.Save((Join-Path $Out 'wing.png'), [System.Drawing.Imaging.ImageFormat]::Png)

# fan: donkere schoepen rond het midden
$script:PX = { param($v) $v }; $script:PY = { param($v) $v }
New-Canvas 512 512 ([System.Drawing.Color]::FromArgb(255, 22, 24, 27))
for ($k = 0; $k -lt 22; $k++) {
	$a = $k * 360 / 22
	$st = $G.Save(); $G.TranslateTransform(256, 256); $G.RotateTransform($a)
	$p = New-Object System.Drawing.Drawing2D.GraphicsPath
	$p.AddBezier(-8, -70, -30, -140, -34, -200, -14, -254); $p.AddLine(-14, -254, 22, -254); $p.AddBezier(22, -254, 6, -200, 4, -140, 14, -70); $p.CloseFigure()
	$br = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.PointF -34, 0), (New-Object System.Drawing.PointF 26, 0), ([System.Drawing.Color]::FromArgb(255, 92, 97, 104)), ([System.Drawing.Color]::FromArgb(255, 40, 43, 48))
	$G.FillPath($br, $p); $G.Restore($st)
}
$Bmp.Save((Join-Path $Out 'fan.png'), [System.Drawing.Imaging.ImageFormat]::Png)
Get-ChildItem $Out | Select-Object Name, Length
