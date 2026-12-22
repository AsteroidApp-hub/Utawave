# build-msix.ps1 で作ったパッケージを、その場限りの証明書で署名して実際にインストールし、
# 起動・設定の保存先・終了・アンインストールを確かめる。
# 証明書を「信頼されたユーザー」に入れるため、使い捨ての環境 (CI) か検証機でだけ、管理者で実行すること。
#
#   -Virtualized : 予備の構成 (書き込みを隔離) の期待値で確かめる
param(
    [Parameter(Mandatory)] [string] $Package,
    [Parameter(Mandatory)] [string] $ReportDir,
    [switch] $Virtualized
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force -Path $ReportDir | Out-Null
$failures = [Collections.Generic.List[string]]::new()
function Check([bool] $ok, [string] $what) {
    Write-Host ("[{0}] {1}" -f ($(if ($ok) { 'OK' } else { 'NG' })), $what)
    if (-not $ok) { $failures.Add($what) }
}

# ── 署名 ──
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path $Package))
$reader = [IO.StreamReader]::new($zip.GetEntry('AppxManifest.xml').Open())
$identity = ([xml] $reader.ReadToEnd()).Package.Identity
$reader.Dispose(); $zip.Dispose()

$signed = Join-Path $ReportDir 'signed-for-test.msix'
Copy-Item $Package $signed -Force
$cert = New-SelfSignedCertificate -Type Custom -Subject $identity.Publisher -KeyUsage DigitalSignature `
    -CertStoreLocation Cert:\CurrentUser\My -FriendlyName 'Utawave MSIX test' `
    -TextExtension '2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}'
$cer = Join-Path $ReportDir 'test.cer'
Export-Certificate -Cert $cert -FilePath $cer | Out-Null
$trusted = Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\TrustedPeople
$signtool = (Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\signtool.exe" |
    Sort-Object { [version] $_.Directory.Parent.Name } | Select-Object -Last 1).FullName
& $signtool sign /fd SHA256 /sha1 $cert.Thumbprint $signed | Out-Host
if ($LASTEXITCODE -ne 0) { throw 'signtool が失敗しました' }

try {
    # ── インストール ──
    $logs = Join-Path $env:APPDATA 'Utawave\Logs'      # アプリが起動時に作るフォルダ
    if (Test-Path "$env:APPDATA\Utawave") { throw "$env:APPDATA\Utawave が既にあります (使い捨ての環境で実行してください)" }
    Add-AppxPackage $signed
    $pkg = Get-AppxPackage $identity.Name
    Check ($null -ne $pkg) "インストールできる ($($pkg.PackageFullName))"
    icacls "$($pkg.InstallLocation)\Docs\help.html" | Out-Host

    # ── 起動 ──
    Start-Process "shell:AppsFolder\$($pkg.PackageFamilyName)!Utawave"
    $app = $null
    foreach ($i in 1..30) {
        Start-Sleep 1
        $app = Get-Process Utawave -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($app -and $app.MainWindowHandle -ne 0) { break }
    }
    Check ($null -ne $app) '起動する'
    if ($app) {
        Check ($app.Path -like "$($pkg.InstallLocation)\*") "パッケージの exe が動いている ($($app.Path))"
        Check ($app.MainWindowHandle -ne 0) "画面が出る (`"$($app.MainWindowTitle)`")"
        Start-Sleep 5
        $app.Refresh()
        Check (-not $app.HasExited) '起動後に落ちない'

        Add-Type -AssemblyName System.Windows.Forms, System.Drawing
        try {
            $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
            $shot = [Drawing.Bitmap]::new($b.Width, $b.Height)
            [Drawing.Graphics]::FromImage($shot).CopyFromScreen($b.Location, [Drawing.Point]::Empty, $b.Size)
            $shot.Save((Join-Path $ReportDir 'screenshot.png'))
        } catch { Write-Host "画面の撮影はできませんでした: $_" }

        # ── 設定の保存先 (パッケージの外から見えるか) ──
        Check ((Test-Path $logs) -ne [bool] $Virtualized) `
            "AppData への書き込みが $(if ($Virtualized) { 'パッケージ専用の場所へ隔離される' } else { '普段の場所に入る' })"

        # ── 終了 ──
        [void] $app.CloseMainWindow()
        Check ($app.WaitForExit(15000)) '閉じる操作で終了する'
    }

    # ── パッケージの中から見た動き ──
    # 一時フォルダ: ヘルプはここへ写してブラウザで開くので、外から見えないと開けない
    # レジストリ  : プラグインの認証や設定
    # -PreventBreakaway が無いと、子プロセスの reg.exe がパッケージの外で動いて確認にならない
    $probe = Join-Path $env:TEMP 'utawave-probe.txt'
    Remove-Item $probe -ErrorAction SilentlyContinue
    Invoke-CommandInDesktopPackage -PackageFamilyName $pkg.PackageFamilyName -AppId Utawave -PreventBreakaway -Command 'cmd.exe' `
        -Args "/c echo probe> `"$probe`" & reg add HKCU\Software\UtawaveProbe /f"
    Start-Sleep 5
    Check (Test-Path $probe) '一時フォルダに書いたファイルが外から見える (ヘルプを開くのに必要)'
    Check ((Test-Path HKCU:\Software\UtawaveProbe) -ne [bool] $Virtualized) `
        "レジストリへの書き込みが $(if ($Virtualized) { '隔離される' } else { '普段の場所に入る' })"
    Remove-Item $probe, HKCU:\Software\UtawaveProbe -ErrorAction SilentlyContinue

    # ── アンインストール ──
    Get-Process Utawave -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$($pkg.InstallLocation)\*" } | Stop-Process -Force
    Remove-AppxPackage $pkg.PackageFullName
    Check ($null -eq (Get-AppxPackage $identity.Name)) 'アンインストールできる'
}
finally {
    Get-AppxPackage $identity.Name | Remove-AppxPackage -ErrorAction SilentlyContinue
    Remove-Item "Cert:\LocalMachine\TrustedPeople\$($trusted.Thumbprint)", "Cert:\CurrentUser\My\$($cert.Thumbprint)" -ErrorAction SilentlyContinue
    Remove-Item $signed, $cer, "$env:APPDATA\Utawave" -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "::error::$_" }
    exit 1
}
Write-Host 'すべて合格'
