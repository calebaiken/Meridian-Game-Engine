# Rebuild the native application icon from the same geometric mark as the toolbar.
Add-Type -AssemblyName System.Drawing
$ErrorActionPreference='Stop'
$path=Join-Path $PSScriptRoot '..\editor\meridian.ico'
$sizes=@(16,24,32,48,64,128,256)
$data=[System.IO.MemoryStream]::new()
$icon=[System.IO.BinaryWriter]::new($data)
$icon.Write([uint16]0)
$icon.Write([uint16]1)
$icon.Write([uint16]$sizes.Count)
$offset=6+16*$sizes.Count
$frames=[System.Collections.Generic.List[byte[]]]::new()
foreach($size in $sizes){
  $img=[Drawing.Bitmap]::new($size,$size)
  $g=[Drawing.Graphics]::FromImage($img)
  $g.SmoothingMode=[Drawing.Drawing2D.SmoothingMode]::AntiAlias
  $g.ScaleTransform($size/128.0,$size/128.0)
  $gold=[Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#F0CA87'))
  $bg=[Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#211B26'))
  $red=[Drawing.SolidBrush]::new([Drawing.ColorTranslator]::FromHtml('#DF758F'))
  $line=[Drawing.Pen]::new($gold,[math]::Max(3.7,90./$size))
  $g.FillEllipse($bg,1,1,126,126)
  $g.DrawEllipse($line,18,18,92,92)
  $g.DrawLine($line,9,64,119,64)
  $g.TranslateTransform(64,64)
  $g.RotateTransform(32)
  $g.DrawEllipse($line,-22,-46,44,92)
  $g.RotateTransform(-32)
  $g.FillPolygon($gold,[Drawing.Point[]]@([Drawing.Point]::new(0,-32),[Drawing.Point]::new(9,0),[Drawing.Point]::new(0,32),[Drawing.Point]::new(-9,0)))
  $g.FillEllipse($red,-9,-55,18,18)
  $bytes=[System.IO.MemoryStream]::new()
  $img.Save($bytes,[Drawing.Imaging.ImageFormat]::Png)
  $frames.Add($bytes.ToArray())
  $icon.Write([byte]($size%256))
  $icon.Write([byte]($size%256))
  $icon.Write([uint16]0)
  $icon.Write([uint16]1)
  $icon.Write([uint16]32)
  $icon.Write([uint32]$bytes.Length)
  $icon.Write([uint32]$offset)
  $offset+=$bytes.Length
  foreach($o in @($bytes,$line,$red,$gold,$bg,$g,$img)){$o.Dispose()}
}
foreach($frame in $frames){$icon.Write($frame)}
[IO.File]::WriteAllBytes($path,$data.ToArray())
$icon.Dispose()
$data.Dispose()
