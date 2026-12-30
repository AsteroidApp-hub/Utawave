# Store に出す前の (署名なしの) MSIX を、自分の Windows 11 で試すためにインストールする。
# その場で作った証明書で「写し」に署名するので、提出する MSIX そのものは変わらない。
# ダブルクリックで使う時は install-for-test.bat / remove-for-test.bat から。Windows PowerShell 5.1 で動く書き方にすること。
#
#   -Package : 試す MSIX。省くと、同じフォルダの Utawave-*-Store.msix
#   -Remove  : 試した版と証明書を片付ける
param(
    [string] $Package,
    [switch] $Remove
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'     # 5.1 では、進み具合の表示がダウンロードを極端に遅くする

function Get-Identity([string] $msix) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($msix)
    try {
        $reader = New-Object IO.StreamReader ($zip.GetEntry('AppxManifest.xml').Open())
        try { ([xml] $reader.ReadToEnd()).Package.Identity } finally { $reader.Dispose() }
    } finally { $zip.Dispose() }
}

function Get-SignTool([string] $work) {
    $tool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\signtool.exe" -ErrorAction SilentlyContinue |
        Sort-Object { [version] $_.Directory.Parent.Name } | Select-Object -Last 1
    if ($tool) { return $tool.FullName }

    # 開発ツールの無い PC では、Microsoft が配っている部品から取り出す (終わったら消す)
    $version = '10.0.26100.9457'
    $sha256  = '4C2E0D85F3490E7F7C065C35B4C47FE913B1BC9627E9711AE349B2CDC7EDC791'
    Write-Host '署名の道具を Microsoft の配布元からダウンロードしています (約 23 MB)...'
    $zip = Join-Path $work 'buildtools.zip'
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    Invoke-WebRequest -UseBasicParsing -OutFile $zip -Uri `
        "https://api.nuget.org/v3-flatcontainer/microsoft.windows.sdk.buildtools/$version/microsoft.windows.sdk.buildtools.$version.nupkg"
    if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $sha256) { throw 'ダウンロードしたファイルが正しくありません。もう一度実行してください' }
    Expand-Archive $zip (Join-Path $work 'buildtools')
    Join-Path $work 'buildtools\bin\10.0.26100.0\x64\signtool.exe'
}

# 証明書の登録と削除だけ、管理者で行う (アプリは、今の利用者にインストールする)
function Invoke-CertUtilAsAdmin([string] $arguments) {
    Write-Host '管理者の許可を求める画面が出たら「はい」を押してください。'
    try { $p = Start-Process certutil.exe -ArgumentList $arguments -Verb RunAs -WindowStyle Hidden -Wait -PassThru }
    catch { throw '管理者の許可が得られなかったので、中止しました' }
    if ($p.ExitCode -ne 0) { throw "証明書の登録か削除に失敗しました ($($p.ExitCode))" }
}

function Remove-TestVersion($identity) {
    $installed = Get-AppxPackage $identity.Name
    if (-not $installed) { return }
    if ("$($installed.SignatureKind)" -eq 'Store') { throw 'Microsoft Store から入れた Utawave があります。先に Windows の「設定」からアンインストールしてください' }
    $running = Get-Process Utawave -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$($installed.InstallLocation)\*" }
    if ($running) { throw '試している Utawave が開いています。曲を保存して閉じてから、もう一度実行してください' }
    Remove-AppxPackage $installed.PackageFullName
    Write-Host "前に試した版を外しました ($($installed.Version))"
}

function Remove-TestCertificates($identity) {
    $old = @(Get-ChildItem Cert:\LocalMachine\TrustedPeople |
        Where-Object { $_.Subject -eq $identity.Publisher -and $_.Issuer -eq $identity.Publisher })
    foreach ($c in $old) { Invoke-CertUtilAsAdmin "-delstore TrustedPeople $($c.Thumbprint)" }
}

$work = Join-Path ([IO.Path]::GetTempPath()) "utawave-store-test-$([guid]::NewGuid().ToString('N'))"
$cert = $null
try {
    if (-not $Package) {
        $found = @(Get-ChildItem $PSScriptRoot -Filter 'Utawave-*-Store.msix')
        if ($found.Count -ne 1) { throw "同じフォルダに Utawave-*-Store.msix を 1 つだけ置いてください (今は $($found.Count) 個)" }
        $Package = $found[0].FullName
    }
    $Package  = (Resolve-Path -LiteralPath $Package).ProviderPath
    $identity = Get-Identity $Package

    Remove-TestVersion $identity
    if ($Remove) {
        Remove-TestCertificates $identity
        Write-Host '片付けが終わりました。曲と、普段の場所にある設定は残しています。' -ForegroundColor Green
        exit 0
    }

    if ([Environment]::OSVersion.Version.Build -lt 22000) { throw 'Windows 11 が必要です' }
    New-Item -ItemType Directory -Path $work | Out-Null
    $signed = Join-Path $work 'signed-for-test.msix'
    $cer    = Join-Path $work 'test.cer'
    Copy-Item -LiteralPath $Package $signed

    $signtool = Get-SignTool $work
    $cert = New-SelfSignedCertificate -Type Custom -Subject $identity.Publisher -KeyUsage DigitalSignature `
        -CertStoreLocation Cert:\CurrentUser\My -FriendlyName 'Utawave Store test' -NotAfter (Get-Date).AddDays(30) `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    Export-Certificate -Cert $cert -FilePath $cer | Out-Null
    & $signtool sign /fd SHA256 /sha1 $cert.Thumbprint $signed | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "署名に失敗しました ($LASTEXITCODE)" }

    Invoke-CertUtilAsAdmin "-f -addstore TrustedPeople `"$cer`""
    Add-AppxPackage $signed
    $installed = Get-AppxPackage $identity.Name
    if (-not $installed) { throw 'インストールできませんでした' }

    Write-Host "インストールしました: $($installed.PackageFullName)" -ForegroundColor Green
    Write-Host '試し終わったら remove-for-test.bat で片付けてください (Store から入れる前にも必要です)。'
    Start-Process "shell:AppsFolder\$($installed.PackageFamilyName)!Utawave"
}
catch {
    Write-Host "うまくいきませんでした: $_" -ForegroundColor Red
    exit 1
}
finally {
    # 署名の鍵はすぐ消す。残すと、この PC が信頼する署名をあとから作れてしまう
    if ($cert) { Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey -ErrorAction SilentlyContinue }
    if (Test-Path $work) { Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue }
}
