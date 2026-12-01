# Tekent de beschilderingen uit jobs.json (gemaakt door airlines.js): per toestel en maatschappij één atlas (romp links/rechts, kielvlak, motor, vleugeltip).
param([string]$Jobs = (Join-Path $PSScriptRoot 'jobs.json'), [string]$Only = '')
Add-Type -AssemblyName System.Drawing
$data = Get-Content -Raw -Encoding UTF8 $Jobs | ConvertFrom-Json
$Out = Join-Path $PSScriptRoot 'textures\atlas'
New-Item -ItemType Directory -Force $Out | Out-Null
function Get-Color($c) { [System.Drawing.ColorTranslator]::FromHtml($c) }
function New-Brush($c) { New-Object System.Drawing.SolidBrush (Get-Color $c) }

# Eén vlak van de atlas: x0..x1 (meters van de neus), z0..z1, linker- of rechterkant
function Set-Panel($rect, $x0, $x1, $z0, $z1, $left) {
	$script:RX = $rect[0]; $script:RY = $rect[1]; $script:SX = $rect[2] / ($x1 - $x0); $script:SZ = $rect[3] / ($z1 - $z0)
	$script:X0 = $x0; $script:X1 = $x1; $script:Z1 = $z1; $script:LeftSide = $left
	$G.SetClip((New-Object System.Drawing.Rectangle $rect[0], $rect[1], $rect[2], $rect[3]))
}
function VX($x) { if ($LeftSide) { $RX + ($x - $X0) * $SX } else { $RX + ($X1 - $x) * $SX } }
function VZ($z) { $RY + ($Z1 - $z) * $SZ }
function Pts($list) { $r = New-Object 'System.Drawing.PointF[]' $list.Count; for ($i = 0; $i -lt $list.Count; $i++) { $r[$i] = New-Object System.Drawing.PointF ([single](VX $list[$i][0])), ([single](VZ $list[$i][1])) }; , $r }
$Cache = @{}
function Get-Image($file) { if (-not $Cache[$file]) { $Cache[$file] = [System.Drawing.Image]::FromFile($file) }; $Cache[$file] }
# Logo: midden (x, z), breedte wd, hoogte ht in meters; tint = alles in die kleur; rot = graden; mir = 'L' of 'R': op die kant gespiegeld
function Draw-Image($name, $x, $z, $wd, $ht, $tint, $rot, $mir) {
	$im = Get-Image (Join-Path $PSScriptRoot "logos\parts\$name.png")
	$flip = ($mir -eq 'L' -and $LeftSide) -or ($mir -eq 'R' -and -not $LeftSide)
	$st = $G.Save()
	$G.TranslateTransform([single](VX $x), [single](VZ $z)); $G.ScaleTransform([single]$SX, [single]$SZ)
	if ($rot) { $G.RotateTransform([single]$(if ($LeftSide) { -$rot } else { $rot })) }
	if ($flip) { $G.ScaleTransform(-1, 1) }
	$at = New-Object System.Drawing.Imaging.ImageAttributes
	if ($tint) {
		$c = Get-Color $tint; $cm = New-Object System.Drawing.Imaging.ColorMatrix
		$cm.Matrix00 = 0; $cm.Matrix11 = 0; $cm.Matrix22 = 0; $cm.Matrix40 = $c.R / 255; $cm.Matrix41 = $c.G / 255; $cm.Matrix42 = $c.B / 255
		$at.SetColorMatrix($cm)
	}
	$at.SetWrapMode('TileFlipXY')
	$dst = [System.Drawing.PointF[]]@((New-Object System.Drawing.PointF ([single](-$wd / 2)), ([single](-$ht / 2))), (New-Object System.Drawing.PointF ([single]($wd / 2)), ([single](-$ht / 2))), (New-Object System.Drawing.PointF ([single](-$wd / 2)), ([single]($ht / 2))))
	$G.DrawImage($im, $dst, (New-Object System.Drawing.RectangleF 0, 0, $im.Width, $im.Height), [System.Drawing.GraphicsUnit]::Pixel, $at)
	$G.Restore($st)
}
# KLM met kroon: midden x, onderkant z, letterhoogte q, breedte wd
function Draw-Klm($x, $z, $q, $wd, $c) {
	Draw-Ops @(@{ t = 'text'; s = 'KLM'; f = 'Arial Black'; st = 0; ref = 'KLM'; c = $c; z = $z; cap = $q; x0 = $x - $wd / 2; x1 = $x + $wd / 2 })
	$box = { param($a, $b, $e, $g) @{ t = 'poly'; c = $c; p = @(@(($x + $a * $wd), ($z + $e * $q)), @(($x + $b * $wd), ($z + $e * $q)), @(($x + $b * $wd), ($z + $g * $q)), @(($x + $a * $wd), ($z + $g * $q))) } }
	Draw-Ops @((& $box (-0.185) 0.185 1.1 1.3), (& $box (-0.0125) 0.0125 1.8 2.16), (& $box (-0.042) 0.042 1.94 2.03))
	foreach ($k in -0.1875, -0.0625, 0.0625, 0.1875) { Draw-Ops @(@{ t = 'disc'; c = $c; x = $x + $k * $wd; z = $z + 1.61 * $q; r = $wd * 0.058 }) }
}
function Draw-Ops($ops) {
	foreach ($o in $ops) {
		switch ($o.t) {
			'fill' { $G.Clear((Get-Color $o.c)) }
			'poly' { $G.FillPolygon((New-Brush $o.c), (Pts $o.p)) }
			'grad' {
				# verloop van c (bij a) naar c2 (bij b); GDI+ herhaalt het verloop, dus de punten een keer verder en daar effen
				$ax = VX $o.a[0]; $az = VZ $o.a[1]; $dx = (VX $o.b[0]) - $ax; $dz = (VZ $o.b[1]) - $az
				$br = New-Object System.Drawing.Drawing2D.LinearGradientBrush (New-Object System.Drawing.PointF ([single]($ax - $dx)), ([single]($az - $dz))), (New-Object System.Drawing.PointF ([single]($ax + 2 * $dx)), ([single]($az + 2 * $dz))), (Get-Color $o.c), (Get-Color $o.c2)
				$cb = New-Object System.Drawing.Drawing2D.ColorBlend 4
				$cb.Colors = [System.Drawing.Color[]]@((Get-Color $o.c), (Get-Color $o.c), (Get-Color $o.c2), (Get-Color $o.c2)); $cb.Positions = [single[]]@(0, (1 / 3), (2 / 3), 1)
				$br.InterpolationColors = $cb
				$G.FillPolygon($br, (Pts $o.p))
			}
			'line' { $pen = New-Object System.Drawing.Pen (Get-Color $o.c), ([single]($o.w * $SZ)); $pen.LineJoin = 'Round'; $pen.StartCap = 'Round'; $pen.EndCap = 'Round'; $G.DrawLines($pen, (Pts $o.p)) }
			'disc' { $cx = VX $o.x; $cz = VZ $o.z; $G.FillEllipse((New-Brush $o.c), [single]($cx - $o.r * $SX), [single]($cz - $o.r * $SZ), [single](2 * $o.r * $SX), [single](2 * $o.r * $SZ)) }
			'ring' {
				$cx = VX $o.x; $cz = VZ $o.z; $path = New-Object System.Drawing.Drawing2D.GraphicsPath
				$path.AddEllipse([single]($cx - $o.r * $SX), [single]($cz - $o.r * $SZ), [single](2 * $o.r * $SX), [single](2 * $o.r * $SZ))
				$q = $o.r - $o.w; $path.AddEllipse([single]($cx - $q * $SX), [single]($cz - $q * $SZ), [single](2 * $q * $SX), [single](2 * $q * $SZ))
				$G.FillPath((New-Brush $o.c), $path)
			}
			'polyu' {
				# een vorm die op beide kanten hetzelfde leest (letters, sterren): punten t.o.v. het midden
				$cx = VX $o.x; $cz = VZ $o.z; $r = New-Object 'System.Drawing.PointF[]' $o.p.Count
				for ($i = 0; $i -lt $o.p.Count; $i++) { $r[$i] = New-Object System.Drawing.PointF ([single]($cx + $o.p[$i][0] * $SX)), ([single]($cz - $o.p[$i][1] * $SZ)) }
				$G.FillPolygon((New-Brush $o.c), $r)
			}
			'img' { Draw-Image $o.n $o.x $o.z $o.w $o.h $o.c $o.rot $o.mir }
			'layer' { $f = Join-Path $PSScriptRoot ('textures\layers\' + $o.f + $(if ($LeftSide) { '_left' } else { '_right' }) + '.png'); $im = Get-Image $f; $G.DrawImage($im, [int]$RX, [int]$RY, [int]$im.Width, [int]$im.Height) }
			'seq' {
				$parts = @(); $total = 0.0
				foreach ($i in $o.items) {
					if ($i.klm) { $wd = $i.klm } elseif ($i.img) { $wd = $i.w } else {
						$fam = New-Object System.Drawing.FontFamily $i.f
						$path = New-Object System.Drawing.Drawing2D.GraphicsPath; $path.AddString($i.s, $fam, [int]$i.st, 100, (New-Object System.Drawing.PointF 0, 0), [System.Drawing.StringFormat]::GenericTypographic)
						$ref = New-Object System.Drawing.Drawing2D.GraphicsPath; $ref.AddString($(if ($i.ref) { $i.ref } else { 'H' }), $fam, [int]$i.st, 100, (New-Object System.Drawing.PointF 0, 0), [System.Drawing.StringFormat]::GenericTypographic)
						$wd = $path.GetBounds().Width / $ref.GetBounds().Height * $i.cap * $(if ($i.k) { $i.k } else { 1 })
					}
					$parts += $wd; $total += $wd + $(if ($i.gap) { $i.gap } else { 0 })
				}
				# in beeld altijd van links naar rechts; rechts begint het blok dus achteraan
				$at = if ($LeftSide) { $o.x0 } else { $o.x0 + $total }
				for ($q = 0; $q -lt $parts.Count; $q++) {
					$i = $o.items[$q]; $wd = $parts[$q]; $z = $o.z + $(if ($i.dz) { $i.dz } else { 0 })
					$xa = $at; $xb = if ($LeftSide) { $at + $wd } else { $at - $wd }
					if ($i.klm) { Draw-Klm (($xa + $xb) / 2) $z $i.cap $i.klm $i.c }
					elseif ($i.img) { Draw-Image $i.img (($xa + $xb) / 2) ($z + $i.h / 2) $i.w $i.h $i.c 0 $i.mir }
					else { Draw-Ops @(@{ t = 'text'; s = $i.s; f = $i.f; st = $i.st; ref = $i.ref; c = $i.c; z = $z; cap = $i.cap; x0 = [math]::Min($xa, $xb); x1 = [math]::Max($xa, $xb) }) }
					$step = $wd + $(if ($i.gap) { $i.gap } else { 0 }); $at = if ($LeftSide) { $at + $step } else { $at - $step }
				}
			}
			'text' {
				$path = New-Object System.Drawing.Drawing2D.GraphicsPath; $ref = New-Object System.Drawing.Drawing2D.GraphicsPath
				$fam = New-Object System.Drawing.FontFamily $o.f
				$path.AddString($o.s, $fam, [int]$o.st, 100, (New-Object System.Drawing.PointF 0, 0), [System.Drawing.StringFormat]::GenericTypographic)
				$ref.AddString($(if ($o.ref) { $o.ref } else { 'H' }), $fam, [int]$o.st, 100, (New-Object System.Drawing.PointF 0, 0), [System.Drawing.StringFormat]::GenericTypographic)
				$b = $path.GetBounds(); $c = $ref.GetBounds()
				# zonder x1: de natuurlijke breedte van de letters (k = uitrekken)
				$xe = if ($null -ne $o.x1) { $o.x1 } else { $o.x0 + $b.Width / $c.Height * $o.cap * $(if ($o.k) { $o.k } else { 1 }) }
				$vx0 = [math]::Min((VX $o.x0), (VX $xe)); $vx1 = [math]::Max((VX $o.x0), (VX $xe))
				$m = New-Object System.Drawing.Drawing2D.Matrix
				$m.Translate([single]$vx0, [single](VZ ($o.z + $o.cap))); $m.Scale([single](($vx1 - $vx0) / $b.Width), [single](($o.cap * $SZ) / $c.Height)); $m.Translate(-$b.X, -$c.Y)
				$path.Transform($m); $G.FillPath((New-Brush $o.c), $path)
			}
		}
	}
}
$A = $data.atlas
foreach ($job in $data.jobs) {
	if ($Only -and -not ($Only.Split(',') -contains $job.name)) { continue }
	$Bmp = New-Object System.Drawing.Bitmap $A.w, $A.h
	$G = [System.Drawing.Graphics]::FromImage($Bmp); $G.SmoothingMode = 'AntiAlias'; $G.PixelOffsetMode = 'HighQuality'; $G.InterpolationMode = 'HighQualityBicubic'
	$G.Clear((Get-Color $job.base))
	$B = $job.body
	foreach ($side in 'LEFT', 'RIGHT') {
		$left = $side -eq 'LEFT'
		Set-Panel $A."SKIN_$side" 0 $B.L $B.zBot $B.zTop $left; Draw-Ops $job.skin
		Set-Panel $A."FIN_$side" $B.fin.x0 $B.fin.x1 $B.fin.z0 $B.fin.z1 $left; Draw-Ops $job.fin
		if ($B.engine) { Set-Panel $A."ENGINE_$side" $B.engine.x0 $B.engine.x1 $B.engine.z0 $B.engine.z1 $left; Draw-Ops $job.engine }
	}
	$t = $A.TIP; $G.SetClip((New-Object System.Drawing.Rectangle $t[0], $t[1], $t[2], $t[3])); $G.Clear((Get-Color $job.tip)); $G.ResetClip()
	$Bmp.Save((Join-Path $Out ($job.name + '.png')), [System.Drawing.Imaging.ImageFormat]::Png)
	$G.Dispose(); $Bmp.Dispose()
	Write-Output $job.name
}
