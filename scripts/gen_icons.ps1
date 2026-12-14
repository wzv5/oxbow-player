# 生成 Oxbow 的图标资源（N212 / N207）：主程序三件（oxbow.ico / oxbow.svg / oxbow.png）、
# 逐扩展名文件关联图标（四档 + 一枚无后缀默认图标 + assoc_icons.rc），以及 macOS 的两份
# 矢量源（macos/oxbow.svg 应用图标、macos/document.svg 文稿图标）。
#
# 维护者本机手工执行、产物入库：构建只编译入库的 .rc、只拷贝入库的图标，CI 与常规构建
# 都不跑本脚本（生成机的字体与 GDI 行为因此不进入构建链）。任一步失败即非零退出，已写出
# 的半套产物由调用者清理；macOS 的栅格格式由 scripts/macos_icons.sh 从矢量源转换。
#
# 用法：pwsh -NoProfile -File gen_icons.ps1 [-OutDir <入库目录>] [-Sheet <preview.png>]
#                                      [-PreviewExtensions mkv,mp4,...]
#   OutDir 缺省 ..\icon：主程序三件落在该目录根，文件图标落在 assoc 子目录，macOS 的
#   矢量源落在 macos 子目录；-Sheet 只出预览样张，不参与入库；-PreviewExtensions 决定
#   样张展示哪几枚（最多 5 个，逗号分隔——pwsh -File 把 "mp4,flac" 整个塞进一个元素，
#   脚本内自己再切）。
#
# 标签文字用 GraphicsPath + FillMode.Winding，不用 TextRenderer：GDI 会把 Google Sans Flex
# 的分档族认成 Italic（字整体倾斜），而 TextRenderer 走 ClearType，写进 ARGB 图标会带彩色
# 亚像素边。Winding 不能省：GraphicsPath 默认 Alternate，AddString 不改它，笔画重叠处会被挖空。

param(
    [string]$OutDir = (Join-Path $PSScriptRoot '..\icon'),
    [string]$Sheet = '',
    [string[]]$PreviewExtensions = @('mkv', 'mp4', 'mp3', 'flac', 'webm')
)

$ErrorActionPreference = 'Stop'
if (-not $OutDir) { throw '输出目录为空' }
Add-Type -AssemblyName System.Drawing

# ==================== 手动微调区 ====================
# 字体族名必须是本机已安装的；Google Sans Flex 的分档名带字重，如 'Google Sans Flex Medium'
$LabelFontName = 'Google Sans Flex Medium'
# 字重：Regular / Bold。分档族本身已带目标字重，用 Regular
$LabelFontStyle = 'Regular'
# 字面高度（cap，256 档像素），32/48 档按 size/256 等比缩放；黑框高度固定 0.25H 不随字号变
$LabelFontSize = 48
# 程序 logo 占画布高度的比例
$LogoScale = 0.7
# 纸张抗锯齿下限：16/32/48 是 1px 边框，开 AA 会糊成灰边；256 的 2px 边框要 AA，
# 否则折角斜边出台阶。想让 256 也硬边就改到 1000。
$PaperAAFromSize = 256
# ===================================================

# 固定画法参数（不调）；微调区参数不再存副本，函数内直接读 $script:X
$script:LabelHeightRatio = 0.25
$script:PaperWidthRatio = 0.70
$script:PaperHeightRatio = 0.92
$script:PaperTopRatio = 0.04
$script:FoldRatio = 0.20
# 资源 ID 是契约值：与写键侧的命名常量同值（WinAssoc.cpp），默认图标 100、逐扩展名从 101 起
$script:DefaultIconId = 100
$script:IconIdBase = 101
# 程序图标与逐扩展名图标共用这四档
$script:Sizes = @(16, 32, 48, 256)

# ---------- macOS 矢量源（N207） ----------
# macOS 系统图标统一留 100 单位透明边（底板 824/1024），铺满画布会在 Dock 里比邻居大一圈；
# 标记按圆环外径占底板宽 0.80 定；文稿图标不画底板，沿用 assoc/default.ico 那张纸
$script:MacPlateInset = 100
$script:MacPlateRadius = 185
$script:MacMarkPlateRatio = 0.80
$script:MacPlateTop = '#FFFFFF'
$script:MacPlateBottom = '#E9EAF0'
$script:MacPaperFill = '#FFFFFF'
$script:MacPaperStroke = '#8C8C8C'
# 纸边在 1024 画布上 8 单位，与 Windows 侧 256 档的 2px 同比例
$script:MacPaperStrokeWidth = 8
$script:MacFoldFill = '#E8EBF0'

# ---------- Oxbow 标记（1024 基准单位，数值取自原手写 icon/oxbow.svg） ----------
# ico / svg / png 与图标中央的 logo 都从这一组数出，改标记只改这里
$script:MarkBox = 1024
$script:MarkCenter = 512
$script:RingRadius = 285
$script:RingStroke = 150
$script:RingStartDeg = 45
$script:RingSweepDeg = 270
$script:MarkGradFrom = @(140, 140)
$script:MarkGradTo = @(900, 900)
$script:MarkColorFrom = [System.Drawing.Color]::FromArgb(255, 55, 211, 192)
$script:MarkColorTo = [System.Drawing.Color]::FromArgb(255, 79, 107, 255)
$script:ArrowColor = [System.Drawing.Color]::FromArgb(255, 255, 107, 74)
$script:ArrowStroke = 30
$script:ArrowPoints = @(512, 357, 790, 512, 512, 667)

# ---------- 扩展名清单（副本，不解析源码） ----------
# 两张表是 src/Constants.h 的副本，顺序即 ID 顺序（ID = 101 + 序号）：
# 视频表对应 defaultVideoExtensions()，音频表对应 defaultAudioExtensions()。
# 改扩展名必须两处同改，否则 DefaultIcon 会指向 oxbowiconlib.dll 里不存在的资源 ID。
$script:VideoExtensions = @(
    '3g2', '3gp', 'avi', 'flv', 'ivf', 'm2ts', 'm4v', 'mj2', 'mkv', 'mov',
    'mp4', 'mpeg', 'mpg', 'mxf', 'ogv', 'rmvb', 'ts', 'webm', 'wmv', 'y4m'
)
$script:AudioExtensions = @(
    'aac', 'ac3', 'aiff', 'ape', 'au', 'dts', 'eac3', 'flac', 'm4a', 'mka',
    'mp3', 'oga', 'ogg', 'ogm', 'opus', 'thd', 'wav', 'wma', 'wv'
)

# 视频表在前、音频表在后；去重保序与 defaultMediaExtensions() 同口径，否则 ID 会错位。
# 表项拼错只会在 .rc 的 ID 序列上露馅（不报错），故先逐项校验字符集。
$extensions = [System.Collections.Generic.List[string]]::new()
foreach ($ext in ($script:VideoExtensions + $script:AudioExtensions)) {
    $name = "$ext".Trim().TrimStart('.').ToLowerInvariant()
    if ($name -notmatch '^[a-z0-9-]+$') {
        throw "扩展名不合规：'$ext'（只允许小写字母、数字与连字符）"
    }
    if ($extensions.Contains($name)) {
        Write-Warning "扩展名重复：$name，按首次出现保留"
        continue
    }
    $extensions.Add($name)
}
if ($extensions.Count -eq 0) { throw '扩展名表为空' }

Write-Host ("扩展名 {0} 个：{1}" -f $extensions.Count, ($extensions -join ', '))

# ---------- 绘图 ----------

$paperFill = [System.Drawing.Color]::FromArgb(255, 255, 255, 255)
$paperBorderLight = [System.Drawing.Color]::FromArgb(255, 140, 140, 140)
$paperBorderSmall = [System.Drawing.Color]::FromArgb(255, 168, 173, 182)
$foldFill = [System.Drawing.Color]::FromArgb(255, 232, 235, 240)
$labelFill = [System.Drawing.Color]::FromArgb(255, 0, 0, 0)
$labelText = [System.Drawing.Color]::FromArgb(255, 255, 255, 255)

# 纸张轮廓：五点多边形，右上角让给折角
function New-PaperPath([float]$x, [float]$y, [float]$w, [float]$h, [float]$fold) {
    $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $fold = [Math]::Max(1.0, [Math]::Min($fold, $w / 2))
    $path.AddPolygon([System.Drawing.PointF[]]@(
        [System.Drawing.PointF]::new($x, $y),
        [System.Drawing.PointF]::new(($x + $w - $fold), $y),
        [System.Drawing.PointF]::new(($x + $w), ($y + $fold)),
        [System.Drawing.PointF]::new(($x + $w), ($y + $h)),
        [System.Drawing.PointF]::new($x, ($y + $h))
    ))
    return $path
}

function Draw-Mark($g, [float]$cx, [float]$cy, [float]$box) {
    if ($box -le 0) { return }
    $scale = $box / $script:MarkBox
    $left = $cx - $box / 2
    $top = $cy - $box / 2

    # 端帽取圆头，对齐原 svg 的 stroke-linecap=round
    $radius = $script:RingRadius * $scale
    $stroke = $script:RingStroke * $scale
    $rect = [System.Drawing.RectangleF]::new(($cx - $radius), ($cy - $radius), (2 * $radius), (2 * $radius))
    $gradient = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
        [System.Drawing.PointF]::new(($left + $script:MarkGradFrom[0] * $scale), ($top + $script:MarkGradFrom[1] * $scale)),
        [System.Drawing.PointF]::new(($left + $script:MarkGradTo[0] * $scale), ($top + $script:MarkGradTo[1] * $scale)),
        $script:MarkColorFrom, $script:MarkColorTo)
    $pen = [System.Drawing.Pen]::new($gradient, [float]$stroke)
    $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $g.DrawArc($pen, $rect, $script:RingStartDeg, $script:RingSweepDeg)
    $pen.Dispose()
    $gradient.Dispose()

    # 填充之外再描同色边取圆角：svg 是 stroke-linejoin=round，FillPolygon 给的是尖角
    $points = [System.Drawing.PointF[]]::new(3)
    for ($i = 0; $i -lt 3; $i++) {
        $points[$i] = [System.Drawing.PointF]::new(($left + $script:ArrowPoints[2 * $i] * $scale),
                                                   ($top + $script:ArrowPoints[2 * $i + 1] * $scale))
    }
    $brush = [System.Drawing.SolidBrush]::new($script:ArrowColor)
    $g.FillPolygon($brush, $points)
    $brush.Dispose()
    $arrowPen = [System.Drawing.Pen]::new($script:ArrowColor, [float]($script:ArrowStroke * $scale))
    $arrowPen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $g.DrawPolygon($arrowPen, $points)
    $arrowPen.Dispose()
}

function Render-ProgramIcon([int]$size) {
    $bmp = [System.Drawing.Bitmap]::new($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    try {
        $g.Clear([System.Drawing.Color]::Transparent)
        $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
        $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
        # 无底板：标记铺满画布，标记自身的留白就是图标内边距
        Draw-Mark $g ($size / 2) ($size / 2) $size
    } finally {
        $g.Dispose()
    }
    return $bmp
}

function Write-MarkSvg([string]$path) {
    $mark = Get-MarkSvgParts 2
    Write-SvgFile $path 'oxbow' $mark.Defs $mark.Body
}

# ---------- SVG 输出 ----------
# 一份几何、多个外套：标记的半径、描边、箭头、配色只在上面的常量里改

function Get-MarkSvgParts([int]$BodyIndent = 2) {
    $d = [Math]::Round([Math]::Cos([Math]::PI / 4) * $script:RingRadius, 1)
    $startX = $script:MarkCenter + $d
    $startY = $script:MarkCenter + $d
    $endY = $script:MarkCenter - $d
    $hex = { param($c) '#{0:X2}{1:X2}{2:X2}' -f $c.R, $c.G, $c.B }
    $pad = ' ' * $BodyIndent
    return @{
        Defs = @(
            ('    <linearGradient id="bend" x1="{0}" y1="{1}" x2="{2}" y2="{3}" gradientUnits="userSpaceOnUse">' -f
                $script:MarkGradFrom[0], $script:MarkGradFrom[1], $script:MarkGradTo[0], $script:MarkGradTo[1]),
            ('      <stop offset="0" stop-color="{0}"/>' -f (& $hex $script:MarkColorFrom)),
            ('      <stop offset="1" stop-color="{0}"/>' -f (& $hex $script:MarkColorTo)),
            '    </linearGradient>'
        )
        Body = @(
            ('{0}<path d="M {1} {2} A {3} {3} 0 1 1 {4} {5}"' -f
                $pad, $startX, $startY, $script:RingRadius, ($script:MarkCenter + $d), $endY),
            ('{0}      fill="none" stroke="url(#bend)" stroke-width="{1}" stroke-linecap="round"/>' -f
                $pad, $script:RingStroke),
            ('{0}<path d="M {1} {2} L {3} {4} L {5} {6} Z"' -f
                $pad, $script:ArrowPoints[0], $script:ArrowPoints[1], $script:ArrowPoints[2],
                $script:ArrowPoints[3], $script:ArrowPoints[4], $script:ArrowPoints[5]),
            ('{0}      fill="{1}" stroke="{1}" stroke-width="{2}" stroke-linejoin="round"/>' -f
                $pad, (& $hex $script:ArrowColor), $script:ArrowStroke)
        )
    }
}

function Write-SvgFile([string]$path, [string]$title, [string[]]$defs, [string[]]$content) {
    $lines = @(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024" width="1024" height="1024">',
        ('  <title>{0}</title>' -f $title)
    )
    if ($defs.Count -gt 0) { $lines += @('  <defs>') + $defs + @('  </defs>') }
    $lines += $content + @('</svg>')
    [System.IO.File]::WriteAllText($path, (($lines -join "`n") + "`n"), [System.Text.UTF8Encoding]::new($false))
}

function Write-MacAppSvg([string]$path) {
    # 底板圆角居中，标记按外径占底板宽的比例缩放；大小档由系统从这份矢量切
    $mark = Get-MarkSvgParts 4
    $defs = @(
        '    <linearGradient id="plate" x1="0" y1="0" x2="0" y2="1">',
        ('      <stop offset="0" stop-color="{0}"/>' -f $script:MacPlateTop),
        ('      <stop offset="1" stop-color="{0}"/>' -f $script:MacPlateBottom),
        '    </linearGradient>'
    ) + $mark.Defs
    $side = $script:MarkBox - 2 * $script:MacPlateInset
    # 圆环描边的外沿才是视觉外径：半径 + 半个描边
    $ringOuter = 2 * ($script:RingRadius + $script:RingStroke / 2)
    $markScale = [Math]::Round($script:MacMarkPlateRatio * $side / $ringOuter, 3)
    $content = @(
        ('  <rect x="{0}" y="{0}" width="{1}" height="{1}" rx="{2}" fill="url(#plate)"/>' -f
            $script:MacPlateInset, $side, $script:MacPlateRadius),
        ('  <g transform="translate({0} {0}) scale({1}) translate(-{0} -{0})">' -f
            $script:MarkCenter, $markScale)
    ) + $mark.Body + @('  </g>')
    Write-SvgFile $path 'oxbow' $defs $content
}

function Write-MacDocumentSvg([string]$path) {
    # 与 assoc/default.ico 同一张纸：纸的比值取上面的 Paper* / Fold，标记直径取纸宽
    $mark = Get-MarkSvgParts 4
    $size = [double]$script:MarkBox
    $pw = [Math]::Round($script:PaperWidthRatio * $size)
    $ph = [Math]::Round($script:PaperHeightRatio * $size)
    $px = [Math]::Round(($size - $pw) / 2)
    $py = [Math]::Round($script:PaperTopRatio * $size)
    $fold = [Math]::Round($script:FoldRatio * $size)
    $right = $px + $pw
    $bottom = $py + $ph
    $markScale = [Math]::Round($pw / $script:MarkBox, 3)
    $content = @(
        ('  <path d="M {0} {1} H {2} L {3} {4} V {5} H {0} Z"' -f
            $px, $py, ($right - $fold), $right, ($py + $fold), $bottom),
        ('        fill="{0}" stroke="{1}" stroke-width="{2}" stroke-linejoin="round"/>' -f
            $script:MacPaperFill, $script:MacPaperStroke, $script:MacPaperStrokeWidth),
        ('  <path d="M {0} {1} L {2} {3} L {0} {4} Z"' -f
            ($right - $fold), $py, $right, ($py + $fold), ($py + $fold)),
        ('        fill="{0}" stroke="{1}" stroke-width="{2}" stroke-linejoin="round"/>' -f
            $script:MacFoldFill, $script:MacPaperStroke, $script:MacPaperStrokeWidth),
        ('  <g transform="translate({0} {1}) scale({2}) translate(-{3} -{3})">' -f
            ($px + $pw / 2), ($size / 2), $markScale, $script:MarkCenter)
    ) + $mark.Body + @('  </g>')
    Write-SvgFile $path 'oxbow document' $mark.Defs $content
}

function Draw-Label($g, [float]$size, [string]$ext) {
    if ([string]::IsNullOrWhiteSpace($ext)) { return }
    $targetCap = [float]($script:LabelFontSize * $size / 256.0)
    if ($targetCap -lt 2) { return }
    $text = $ext.ToUpperInvariant()
    $style = if ($script:LabelFontStyle -eq 'Bold') { [System.Drawing.FontStyle]::Bold } else { [System.Drawing.FontStyle]::Regular }

    $family = $null
    $probe = $null
    try {
        try { $family = [System.Drawing.FontFamily]::new($script:LabelFontName) }
        catch { $family = [System.Drawing.FontFamily]::GenericSansSerif }

        # 用字形轮廓量 cap height：100 号 em 下的包围盒就是字面高
        $probe = [System.Drawing.Drawing2D.GraphicsPath]::new()
        $probe.AddString($text, $family, [int]$style, [float]100,
            [System.Drawing.PointF]::new(0, 0), [System.Drawing.StringFormat]::GenericTypographic)
        # 字形轮廓常有自相交/重叠：默认 Alternate 会把重叠区挖空，必须 Winding
        $probe.FillMode = [System.Drawing.Drawing2D.FillMode]::Winding
        $bounds = $probe.GetBounds()
        if ($bounds.Height -le 0) { throw "字形轮廓高度为 0：$text" }
        $scale = $targetCap / $bounds.Height
        $m = [System.Drawing.Drawing2D.Matrix]::new()
        $m.Scale($scale, $scale)
        $probe.Transform($m)
        $m.Dispose()
        $bounds = $probe.GetBounds()

        $labelHeight = [float]($script:LabelHeightRatio * $size)
        $pad = [float][Math]::Max(1, [Math]::Round($size / 24.0))
        $labelWidth = [float][Math]::Min($size, $bounds.Width + 2 * $pad)
        $x = $size - $labelWidth
        $y = $size - $labelHeight

        $brush = [System.Drawing.SolidBrush]::new($labelFill)
        $g.FillRectangle($brush, $x, $y, $labelWidth, $labelHeight)
        $brush.Dispose()

        # 用字形包围盒居中（不是行框）；字号改的是肉眼看到的字面高
        $m2 = [System.Drawing.Drawing2D.Matrix]::new()
        $m2.Translate(($x + ($labelWidth - $bounds.Width) / 2 - $bounds.X),
                      ($y + ($labelHeight - $bounds.Height) / 2 - $bounds.Y))
        $probe.Transform($m2)
        $m2.Dispose()

        # SmoothingMode 由调用方在画 logo 前开到 AntiAlias，这里不再重复设
        $textBrush = [System.Drawing.SolidBrush]::new($labelText)
        $g.FillPath($textBrush, $probe)
        $textBrush.Dispose()
    } finally {
        if ($probe) { $probe.Dispose() }
        if ($family) { $family.Dispose() }
    }
}

function Render-Icon([int]$size, [string]$ext) {
    $bmp = [System.Drawing.Bitmap]::new($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    try {
        $g.Clear([System.Drawing.Color]::Transparent)
        $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
        $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic

        # 纸张关 AA 保 1px 硬边，纸面几何取整让 Inset 描边沿整像素走；开 AA 的档保留浮点几何
        $paperAA = $size -ge $script:PaperAAFromSize
        $g.SmoothingMode = if ($paperAA) { [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias } else { [System.Drawing.Drawing2D.SmoothingMode]::None }
        if ($paperAA) {
            $pw = $script:PaperWidthRatio * $size
            $ph = $script:PaperHeightRatio * $size
            $px = ($size - $pw) / 2
            $py = $script:PaperTopRatio * $size
            $fold = $script:FoldRatio * $size
        } else {
            # 宽度按取整后的值再算左右留边，保证左右相等，16px 档不会偏左
            $pw = [float][Math]::Round($script:PaperWidthRatio * $size)
            $px = [float][Math]::Floor(($size - $pw) / 2)
            $pw = $size - 2 * $px
            $ph = [float][Math]::Round($script:PaperHeightRatio * $size)
            $py = [float][Math]::Round($script:PaperTopRatio * $size)
            $fold = [float][Math]::Round($script:FoldRatio * $size)
        }

        $paper = New-PaperPath $px $py $pw $ph $fold
        $fill = [System.Drawing.SolidBrush]::new($paperFill)
        $g.FillPath($fill, $paper)
        $fill.Dispose()

        $flap = [System.Drawing.Drawing2D.GraphicsPath]::new()
        $flapPoints = @(
            [System.Drawing.PointF]::new(($px + $pw - $fold), $py),
            [System.Drawing.PointF]::new(($px + $pw), ($py + $fold)),
            [System.Drawing.PointF]::new(($px + $pw - $fold), ($py + $fold))
        )
        $flap.AddPolygon([System.Drawing.PointF[]]$flapPoints)
        $flapFill = [System.Drawing.SolidBrush]::new($foldFill)
        $g.FillPath($flapFill, $flap)
        $flapFill.Dispose()

        $borderColor = if ($size -le 16) { $paperBorderSmall } else { $paperBorderLight }
        $penWidth = if ($size -ge 256) { 2.0 } else { 1.0 }
        $border = [System.Drawing.Pen]::new($borderColor, [float]$penWidth)
        $border.Alignment = [System.Drawing.Drawing2D.PenAlignment]::Inset
        $g.DrawPath($border, $paper)
        $g.DrawPath($border, $flap)
        $border.Dispose()
        $flap.Dispose()
        $paper.Dispose()

        # logo 与标签文字要抗锯齿，纸张保持硬边
        $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $logoSize = $script:LogoScale * $size
        Draw-Mark $g ($px + $pw / 2) (0.50 * $size) $logoSize

        if ($size -ge 32) { Draw-Label $g $size $ext }
    } finally {
        $g.Dispose()
    }
    return $bmp
}

function Draw-Text($g, [string]$text, [string]$familyName, [float]$em, $brush, [float]$x, [float]$y) {
    $family = $null
    try { $family = [System.Drawing.FontFamily]::new($familyName) }
    catch { $family = [System.Drawing.FontFamily]::GenericSansSerif }
    $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $path.AddString($text, $family, [int][System.Drawing.FontStyle]::Regular, $em,
        [System.Drawing.PointF]::new(0, 0), [System.Drawing.StringFormat]::GenericTypographic)
    # 同 Draw-Label：默认 Alternate 会把重叠笔画挖空
    $path.FillMode = [System.Drawing.Drawing2D.FillMode]::Winding
    $bounds = $path.GetBounds()
    $m = [System.Drawing.Drawing2D.Matrix]::new()
    $m.Translate(($x - $bounds.X), ($y - $bounds.Y))
    $path.Transform($m)
    $g.FillPath($brush, $path)
    $m.Dispose()
    $path.Dispose()
    $family.Dispose()
}

# ---------- ICO 封装 ----------

function Save-Ico([string]$path, $frames) {
    # frames: @(@{ Size = 16; Bytes = <png 字节> }, ...)；256 档宽高字节记 0，色深固定 32bpp
    $ms = [System.IO.MemoryStream]::new()
    $bw = [System.IO.BinaryWriter]::new($ms)
    try {
        $bw.Write([uint16]0)
        $bw.Write([uint16]1)
        $bw.Write([uint16]$frames.Count)
        $offset = 6 + 16 * $frames.Count
        foreach ($frame in $frames) {
            $dim = if ($frame.Size -ge 256) { 0 } else { $frame.Size }
            $bw.Write([byte]$dim)
            $bw.Write([byte]$dim)
            $bw.Write([byte]0)
            $bw.Write([byte]0)
            $bw.Write([uint16]1)
            $bw.Write([uint16]32)
            $bw.Write([uint32]$frame.Bytes.Length)
            $bw.Write([uint32]$offset)
            $offset += $frame.Bytes.Length
        }
        foreach ($frame in $frames) { $bw.Write($frame.Bytes) }
        $bw.Flush()
        [System.IO.File]::WriteAllBytes($path, $ms.ToArray())
    } finally {
        $bw.Dispose()
        $ms.Dispose()
    }
}

function Get-IconFrameBytes([System.Drawing.Bitmap]$bmp) {
    # 全档 PNG 帧：体积约为 DIB 帧四分之一，Vista 起的 shell 与 NSIS 3 都认
    $ms = [System.IO.MemoryStream]::new()
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bytes = $ms.ToArray()
    $ms.Dispose()
    # 前导逗号：不让 PowerShell 把 byte[] 摊成对象数组
    return , $bytes
}

# ---------- 主流程 ----------

# 输出布局：.rc 用裸文件名引用同目录 ico，故图标必须与 .rc 同处 assoc/；
# macOS 的矢量源落 macos/，栅格由 scripts/macos_icons.sh 出
$assocDir = Join-Path $OutDir 'assoc'
$macosDir = Join-Path $OutDir 'macos'
foreach ($dir in @($OutDir, $assocDir, $macosDir)) {
    if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
}

# 样张要复用渲染好的位图，只在 -Sheet 时留存；否则 42 枚 × 4 档就地释放
$script:KeepRendered = [bool]$Sheet
$rendered = @{}

function Save-Rendered([string]$key, [int]$size, $bmp) {
    if ($script:KeepRendered) {
        if (-not $rendered.ContainsKey($key)) { $rendered[$key] = @{} }
        $rendered[$key][$size] = $bmp
    } else {
        $bmp.Dispose()
    }
}

# 程序图标：无底板、标记铺满画布，档位给 oxbow.exe 的 PE 资源与安装器取用
$programFrames = @()
foreach ($size in $script:Sizes) {
    $bmp = Render-ProgramIcon $size
    $programFrames += @{ Size = $size; Bytes = (Get-IconFrameBytes $bmp) }
    Save-Rendered '@program' $size $bmp
}
$programIcoPath = Join-Path $OutDir 'oxbow.ico'
Save-Ico $programIcoPath $programFrames
Write-Host "生成 $programIcoPath"

# 其他平台要的矢量与位图：同一个标记，1024 基准、透明底
$svgPath = Join-Path $OutDir 'oxbow.svg'
Write-MarkSvg $svgPath
Write-Host "生成 $svgPath"

# macOS 的两份矢量源：应用图标（底板 + 标记）与文稿图标（纸 + 标记，同 assoc/default.ico）
$macAppSvg = Join-Path $macosDir 'oxbow.svg'
Write-MacAppSvg $macAppSvg
Write-Host "生成 $macAppSvg"

$macDocSvg = Join-Path $macosDir 'document.svg'
Write-MacDocumentSvg $macDocSvg
Write-Host "生成 $macDocSvg"

$pngBmp = Render-ProgramIcon 1024
$pngPath = Join-Path $OutDir 'oxbow.png'
$pngBmp.Save($pngPath, [System.Drawing.Imaging.ImageFormat]::Png)
$pngBmp.Dispose()
Write-Host "生成 $pngPath"

$rcLines = [System.Collections.Generic.List[string]]::new()
$rcLines.Add('// Generated by scripts/gen_icons.ps1 - do not edit.')

# 默认图标：无后缀、不画标签，既是 Applications\oxbow.exe 的 DefaultIcon 目标
$defaultFrames = @()
foreach ($size in $script:Sizes) {
    $bmp = Render-Icon $size ''
    $defaultFrames += @{ Size = $size; Bytes = (Get-IconFrameBytes $bmp) }
    Save-Rendered '@default' $size $bmp
}
$defaultPath = Join-Path $assocDir 'default.ico'
Save-Ico $defaultPath $defaultFrames
$rcLines.Add(('{0} ICON "default.ico"' -f $script:DefaultIconId))
Write-Host "生成 $defaultPath"

$id = $script:IconIdBase
foreach ($ext in $extensions) {
    $frames = @()
    foreach ($size in $script:Sizes) {
        $bmp = Render-Icon $size $ext
        $frames += @{ Size = $size; Bytes = (Get-IconFrameBytes $bmp) }
        Save-Rendered $ext $size $bmp
    }
    $iconPath = Join-Path $assocDir ($ext + '.ico')
    Save-Ico $iconPath $frames
    $rcLines.Add(('{0} ICON "{1}.ico"' -f $id, $ext))
    Write-Host ("生成 {0}（ID {1}）" -f $iconPath, $id)
    $id++
}

$rcPath = Join-Path $assocDir 'assoc_icons.rc'
[System.IO.File]::WriteAllLines($rcPath, [string[]]$rcLines, [System.Text.UTF8Encoding]::new($false))
Write-Host "生成 $rcPath"

# 回读校验：每枚 ICO 至少能被系统解出一档
$icoPaths = @($programIcoPath, $defaultPath) + @($extensions | ForEach-Object { Join-Path $assocDir ($_ + '.ico') })
foreach ($path in $icoPaths) {
    $icon = [System.Drawing.Icon]::new($path)
    if ($icon.Width -le 0) { throw "ICO 回读失败：$path" }
    $icon.Dispose()
}

# ---------- 预览样张 ----------

if ($Sheet) {
    $canvasW = 1600
    $canvasH = 980
    $sheetBmp = [System.Drawing.Bitmap]::new($canvasW, $canvasH)
    $sg = [System.Drawing.Graphics]::FromImage($sheetBmp)
    try {
        $sg.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $sg.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::AntiAliasGridFit
        $bg = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 242, 243, 245))
        $sg.FillRectangle($bg, 0, 0, $canvasW, $canvasH)
        $bg.Dispose()

        $dark = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 31, 35, 41))
        $muted = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 107, 114, 128))
        Draw-Text $sg 'Oxbow 文件关联图标原型' 'Segoe UI' 24 $dark 48 24
        Draw-Text $sg '白纸折角底图 · 中央 logo · 右下角黑底后缀标签（32px 起）· 16px 不画标签' 'Segoe UI' 13 $muted 48 60

        # pwsh -File 不做逗号切分：-PreviewExtensions mp4,flac 整个落在同一个元素里，这里再切一次
        $exts = @($PreviewExtensions | ForEach-Object { $_ -split ',' } |
                  ForEach-Object { $_.Trim() } | Where-Object { $_ })
        # 一行最多 6 格（5 个后缀 + 默认），再多就画到画布外；后缀必须真在生成表内
        if ($exts.Count -gt 5) { throw "预览后缀最多 5 个：$($exts -join ',')" }
        foreach ($e in $exts) {
            if (-not $rendered.ContainsKey($e)) { throw "预览后缀不在生成表内：$e" }
        }
        $items = $exts + @('@default')

        # 浅色底
        $panel = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 250, 251, 252))
        $sg.FillRectangle($panel, 0, 88, $canvasW, 306)
        $panel.Dispose()
        $step = 258
        $x0 = 50
        $yIcon = 106
        for ($i = 0; $i -lt $items.Count; $i++) {
            $key = $items[$i]
            $bmp = $rendered[$key][256]
            $sg.DrawImageUnscaled($bmp, ($x0 + $i * $step), $yIcon)
            $text = if ($key -eq '@default') { '默认（无后缀）' } else { '.' + $key }
            Draw-Text $sg $text 'Segoe UI' 13 $muted ([float]($x0 + $i * $step)) ([float]($yIcon + 264))
        }

        # 深色底
        $panelDark = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 23, 24, 26))
        $sg.FillRectangle($panelDark, 0, 404, $canvasW, 306)
        $panelDark.Dispose()
        $lightText = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 209, 213, 219))
        for ($i = 0; $i -lt $items.Count; $i++) {
            $key = $items[$i]
            $bmp = $rendered[$key][256]
            $sg.DrawImageUnscaled($bmp, ($x0 + $i * $step), 422)
            $text2 = if ($key -eq '@default') { '默认（无后缀）' } else { '.' + $key }
            Draw-Text $sg $text2 'Segoe UI' 13 $lightText ([float]($x0 + $i * $step)) ([float]686)
        }

        # 实际尺寸（末列是程序图标 oxbow.ico，同一套小尺寸便于对照）
        Draw-Text $sg '实际像素尺寸（末列：程序图标）' 'Segoe UI' 13 $muted 48 726
        $rowY = @{ 48 = 756; 32 = 830; 16 = 892 }
        foreach ($size in @(48, 32, 16)) {
            Draw-Text $sg ('{0}px' -f $size) 'Segoe UI' 13 $dark 48 ([float]($rowY[$size] + [Math]::Max(0, ($size - 13) / 2)))
            for ($i = 0; $i -lt $items.Count; $i++) {
                $bmp = $rendered[$items[$i]][$size]
                $sg.DrawImageUnscaled($bmp, (150 + $i * 90), $rowY[$size])
            }
            $sg.DrawImageUnscaled($rendered['@program'][$size], (150 + $items.Count * 90), $rowY[$size])
        }

        Draw-Text $sg '图标为实际像素，未缩放；可放大查看 100% 细节。' 'Segoe UI' 13 $muted 48 936
        $sg.Flush()
    } finally {
        $sg.Dispose()
    }
    $sheetBmp.Save($Sheet, [System.Drawing.Imaging.ImageFormat]::Png)
    $sheetBmp.Dispose()
    Write-Host "生成 $Sheet"
}

foreach ($key in $rendered.Keys) {
    foreach ($size in $rendered[$key].Keys) { $rendered[$key][$size].Dispose() }
}

Write-Host '完成'
