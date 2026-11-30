# Tekent de romp-beschildering van de KLM 777-300ER "OrangePride" (PH-BVA). Ramen, deuren en de KLM-letters zijn echte vormen in het model.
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

$L = 73.9; $ZTop = 9.2; $ZBot = 2.0     # wat de zijtextuur laat zien
$W = 8192; $H = 1024
# onderrand van de donkerblauwe streep
$Belly = @(@(0, 4.15), @(1.2, 4.10), @(2.5, 4.05), @(4.25, 4.08), @(6.4, 4.25), @(8.5, 4.46), @(12.7, 5.01), @(15, 5.28), @(17, 5.42), @(20, 5.45), @(60, 5.42), @(64, 5.42), @(67, 5.50), @(70, 5.75), @(73.9, 6.22))
# dikte van donkerblauw / + wit / + rood boven die rand
$TDark = @(@(0, 0.06), @(1.5, 0.09), @(6, 0.13), @(18, 0.18), @(24, 0.28), @(28, 0.36), @(64, 0.38), @(73.9, 0.27))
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
	$pts = @(); foreach ($x in $xs) { $pts += Pt $x (Get-At $Belly $x) }; $pts += Pt $L 9.3; $pts += Pt 0 9.3
	$G.FillPolygon((New-Brush $Blue), [System.Drawing.PointF[]]$pts)
	# 2. donkerblauwe streep over de hele lengte
	$pts = @(); foreach ($x in $xs) { $pts += Pt $x (Get-At $Belly $x) }
	foreach ($x in ($xs | Sort-Object -Descending)) { $pts += Pt $x ((Get-At $Belly $x) + (Get-At $TDark $x)) }
	$G.FillPolygon((New-Brush $Dark), [System.Drawing.PointF[]]$pts)
	# 3. de vlag: van achter naar voren over elkaar, elk vlak loopt tot de neus
	$flag = @(
		@($Dark, @(@(35.5, 9.2), @(33.9, 8.35), @(31.2, 6.6), @(28.0, 5.81)), $TDark),
		@($White, @(@(34.2, 9.2), @(32.3, 8.2), @(29.9, 6.5), @(23.5, 5.73)), $TDark),
		@($Red, @(@(32.85, 9.2), @(30.9, 8.2), @(28.0, 6.5), @(19.5, 5.73)), $TWhite),
		@($Orange, @(@(31.2, 9.2), @(29.3, 8.2), @(25.5, 6.35), @(17.0, 5.89)), $TRed))
	foreach ($f in $flag) {
		$pts = @(); foreach ($q in (Get-Bezier $f[1])) { $pts += Pt $q[0] $q[1] }
		$end = $f[1][3][0]
		foreach ($x in ($xs | Where-Object { $_ -lt $end } | Sort-Object -Descending)) { $pts += Pt $x ((Get-At $Belly $x) + (Get-At $f[2] $x)) }
		$pts += Pt 0 9.3; $pts += Pt $f[1][0][0] 9.3
		$G.FillPolygon((New-Brush $f[0]), [System.Drawing.PointF[]]$pts)
	}
	# kin van de neus helemaal oranje
	$pts = @((Pt 0 2.0), (Pt 0 6), (Pt 1.15 6), (Pt 1.05 4.3), (Pt 0.9 2.0))
	$G.FillPolygon((New-Brush $Orange), [System.Drawing.PointF[]]$pts)

	# vrachtluiken en panelen: dunne lijnen op de buik
	$thin = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 160, 165, 170)), 2
	foreach ($d in @(@(13.2, 15.9, 3.0, 4.6), @(52.2, 54.9, 3.2, 4.8), @(57.2, 58.1, 3.9, 4.8))) {
		$a = Vx $d[0]; $b = Vx $d[1]; if ($a -gt $b) { $t = $a; $a = $b; $b = $t }
		if (-not $left -or $d[0] -gt 55) { Add-RoundRect $a $d[2] $b $d[3] 0.12 $null $thin }
	}
	foreach ($x in 10.2, 18.6, 24.0, 46.0, 51.0, 56.0, 61.5, 66.0) {
		$G.DrawLine($thin, (Pt $x 2.0), (Pt $x ((Get-At $Belly $x) - 0.02)))
	}

	# 4. tekst: naam en registratie, op de plek van die van PH-BVN
	$wb = New-Brush $White
	if ($left) { Add-Text 'Nationaal Park De Hoge Veluwe' 7.75 5.42 0.17 3.55 'Segoe UI Semibold' 0 $wb; Add-Text 'PH-BVA' 53.4 6.63 0.42 2.35 'Segoe UI Semibold' 0 $wb }
	else { Add-Text 'De Hoge Veluwe National Park' (Vx 11.2) 5.42 0.17 3.45 'Segoe UI Semibold' 0 $wb; Add-Text 'PH-BVA' (Vx 55.75) 6.63 0.42 2.35 'Segoe UI Semibold' 0 $wb }
	$Bmp.Save((Join-Path $Out "op_$side.png"), [System.Drawing.Imaging.ImageFormat]::Png)

}
Get-ChildItem $Out | Select-Object Name, Length
