# Utawave.exe から Microsoft Store 用の MSIX を作る (署名なし。Store が公開時に署名する)。
# Windows SDK (makepri / makeappx) が必要。通常は .github/workflows/msstore.yml から呼ぶ。
#
#   -Virtualized : AppData / レジストリへの書き込みをパッケージ専用の場所へ隔離する構成で作る。
#                  unvirtualizedResources の利用が審査で認められなかった時の予備
param(
    [Parameter(Mandatory)] [string] $Exe,
    [Parameter(Mandatory)] [ValidatePattern('^[1-9]\d*\.\d+\.\d+$')] [string] $Version,
    [Parameter(Mandatory)] [string] $IdentityName,
    [Parameter(Mandatory)] [string] $Publisher,
    [Parameter(Mandatory)] [string] $PublisherDisplayName,
    [Parameter(Mandatory)] [string] $Output,
    [switch] $Virtualized
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot\..\..").Path

function Find-SdkTool([string] $name) {
    $tool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\$name" -ErrorAction SilentlyContinue |
        Sort-Object { [version] $_.Directory.Parent.Name } | Select-Object -Last 1
    if (-not $tool) { throw "$name が見つかりません (Windows SDK をインストールしてください)" }
    $tool.FullName
}
function Invoke-Tool([string] $tool, [string[]] $arguments) {
    & $tool @arguments | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "$(Split-Path $tool -Leaf) が失敗しました ($LASTEXITCODE)" }
}

$work   = Join-Path ([IO.Path]::GetTempPath()) "utawave-msix-$([guid]::NewGuid().ToString('N'))"
$layout = Join-Path $work 'layout'
$assets = Join-Path $layout 'Assets'
New-Item -ItemType Directory -Force -Path $assets | Out-Null

# ── マニフェスト ──
$xml = Get-Content "$PSScriptRoot\AppxManifest.template.xml" -Raw -Encoding utf8
if ($Virtualized) {
    $xml = [regex]::Replace($xml, '(?s)<!-- BEGIN unvirtualized -->.*?<!-- END unvirtualized -->', '')
}
$values = @{
    IdentityName         = $IdentityName
    Publisher            = $Publisher
    PublisherDisplayName = $PublisherDisplayName
    Version              = "$Version.0"     # 4 桁目は Store の予約で 0 固定
}
foreach ($key in $values.Keys) {
    $xml = $xml.Replace("{{$key}}", [Security.SecurityElement]::Escape($values[$key]))
}
$manifest = Join-Path $layout 'AppxManifest.xml'
[IO.File]::WriteAllText($manifest, $xml, [Text.UTF8Encoding]::new($false))

# ── アイコン (Icon/icon_1024.png から各サイズを作る) ──
Add-Type -AssemblyName System.Drawing
$source = [Drawing.Image]::FromFile("$repo\Icon\icon_1024.png")
function Save-Icon([string] $name, [int] $size, [double] $fill = 1.0) {
    $bitmap = [Drawing.Bitmap]::new($size, $size, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bitmap)
    $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode   = [Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $wrap = [Drawing.Imaging.ImageAttributes]::new()
    $wrap.SetWrapMode([Drawing.Drawing2D.WrapMode]::TileFlipXY)   # 縁に黒い線が出るのを防ぐ
    $side = [int][math]::Round($size * $fill)
    $at   = [int][math]::Floor(($size - $side) / 2)
    $g.DrawImage($source, [Drawing.Rectangle]::new($at, $at, $side, $side),
                 0, 0, $source.Width, $source.Height, [Drawing.GraphicsUnit]::Pixel, $wrap)
    $g.Dispose()
    $bitmap.Save((Join-Path $assets $name), [Drawing.Imaging.ImageFormat]::Png)
    $bitmap.Dispose()
}
foreach ($scale in 100, 125, 150, 200, 400) {
    Save-Icon "StoreLogo.scale-$scale.png"         ([int][math]::Round(50  * $scale / 100))
    Save-Icon "Square44x44Logo.scale-$scale.png"   ([int][math]::Round(44  * $scale / 100))
    Save-Icon "Square150x150Logo.scale-$scale.png" ([int][math]::Round(150 * $scale / 100)) 0.66
}
# タスクバー / スタート / エクスプローラー用。unplated が無いと小さく縮められて台座が付く
foreach ($size in 16, 20, 24, 30, 32, 36, 40, 48, 60, 64, 72, 80, 96, 256) {
    foreach ($form in '', '_altform-unplated', '_altform-lightunplated') {
        Save-Icon "Square44x44Logo.targetsize-$size$form.png" $size
    }
}
$source.Dispose()

# ── resources.pri (アイコンのサイズ違いの索引) ──
# 既定の設定は言語/倍率ごとの別ファイルに分けてしまい、単体の msix では本体が参照できないので分けない。
# 索引対象をアイコンだけにするため、他のファイルを置く前に作る (help.en.html 等が言語別リソース扱いになる)
$makepri = Find-SdkTool 'makepri.exe'
$config  = Join-Path $work 'priconfig.xml'
Invoke-Tool $makepri @('createconfig', '/cf', $config, '/dq', 'ja-JP', '/o')
$pri = [xml](Get-Content $config -Raw)
$pri.SelectNodes("//*[local-name()='packaging']") | ForEach-Object { [void] $_.ParentNode.RemoveChild($_) }
$pri.Save($config)
Invoke-Tool $makepri @('new', '/pr', $layout, '/cf', $config, '/mn', $manifest,
                       '/of', (Join-Path $layout 'resources.pri'), '/o')

# ── 本体とドキュメント ──
Copy-Item $Exe (Join-Path $layout 'Utawave.exe')
$docs = New-Item -ItemType Directory -Force -Path (Join-Path $layout 'Docs')
Copy-Item "$repo\Docs\help*.html", "$repo\THIRD_PARTY_LICENSES.txt" $docs
Copy-Item "$repo\LICENSE" (Join-Path $docs 'LICENSE.txt')

# ── パッケージ化 (makeappx がマニフェストの内容も検査する) ──
$Output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
New-Item -ItemType Directory -Force -Path (Split-Path $Output) | Out-Null
Invoke-Tool (Find-SdkTool 'makeappx.exe') @('pack', '/d', $layout, '/p', $Output, '/o')
Remove-Item $work -Recurse -Force
Write-Host "作成: $Output ($([math]::Round((Get-Item $Output).Length / 1MB, 1)) MB)"
