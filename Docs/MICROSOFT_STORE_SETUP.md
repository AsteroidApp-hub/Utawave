# Microsoft Store 版 (MSIX) の作り方と出し方

Microsoft Store に MSIX 形式で出すための手順。**証明書は要らない** (審査に通ると Store が署名する) ので、
Store からインストールした人には SmartScreen の警告が出ない。個人の開発者登録も無料。

zip / Setup.exe の配布 (`release-build.yml`) とは別のビルドで、互いに影響しない。

---

## 仕組み

| もの | 役割 |
|---|---|
| `-DUTAWAVE_MS_STORE=ON` (CMake) | Store 版だけの違いを有効にする (下の表) |
| `installer/msix/AppxManifest.template.xml` | パッケージの定義 (名前・権限・対応 OS) |
| `installer/msix/build-msix.ps1` | exe・アイコン・ヘルプをまとめて MSIX にする |
| `installer/msix/test-msix.ps1` | その場限りの証明書で署名し、インストール → 起動 → 終了 → アンインストールを確かめる |
| `installer/msix/install-for-test.bat` / `remove-for-test.bat` | 実機で試すためのインストールと片付け (「3. 毎回: 実機で確認する」) |
| `.github/workflows/msstore.yml` | 上の全部を GitHub 上で行う |

### zip / Setup.exe 版との違い

| 項目 | Store 版 | 理由 |
|---|---|---|
| 起動画面の更新通知 | 出さない | Store の製品は Store 経由でだけ更新する決まり (ポリシー 10.2.5)。更新は Store が自動で行う |
| VC++ ランタイム | exe に組み込む | パッケージに DLL を同梱すると、読み込んだ VST もその DLL を使うことになり、より新しいランタイムを必要とする VST が落ちるため |
| ヘルプの開き方 | 一時フォルダへ写してから開く | パッケージの中のファイルはブラウザから読めないことがあるため |
| クラッシュログ | `channel: microsoft-store` の行が入る | 同じ版でも exe が別なので、解決に使う PDB が違う |
| `.uta` の関連付け | なし | 今のアプリは、渡された `.uta` を開く処理を持っていない (ダブルクリックしても起動画面が出るだけ) |

広告枠・寄付リンク・クラッシュレポート (同意制) は同じ。設定の保存先も同じ (`%APPDATA%\Utawave`) なので、
zip / Setup.exe 版から乗り換えても設定はそのまま使える。

### 書き込みの隔離を切っている理由 (`unvirtualizedResources`)

MSIX は既定で、アプリが AppData やレジストリ (HKCU) に新しく書いたものをパッケージ専用の場所へ隔離する。
Utawave の中で動く VST にもこれが及び、

- Utawave の中で行ったプラグインの認証や保存したプリセットが、他の DAW から見えない
- Utawave をアンインストールすると、それらも一緒に消える

となるため、隔離を切っている。ただしこの権限は Microsoft の審査が必要で、説明には「主にゲーム向け」とあり、
**断られる可能性がある**。その時は `...-virtualized` の方の MSIX (隔離あり・この権限なし) を出し直す。
録音・編集・書き出しには影響しない (プロジェクトは「ドキュメント」に入るので隔離されない)。

---

## 1. 最初の 1 回だけ: 開発者登録とアプリ名の予約

1. https://storedeveloper.microsoft.com から**個人**で登録する (無料。個人の Microsoft アカウント・身分証・自撮りが必要)。
   個人から会社への変更は後からできない。**個人アカウントは「事業や職業と関係のない配布」向け**とされているので、
   事業の一部として扱う場合は、先に Microsoft のサポートへどちらになるか確認する。
2. Partner Center で新しいアプリを作り、`Utawave` の名前を予約する (New product → MSIX or PWA app)。
   **3 か月以内に公開しないと予約は取り消される**ので、公開時期が見えてから行う。
3. アプリの「製品管理」→「製品 ID」に出る 3 つの値を、GitHub のリポジトリ変数に**一字一句そのまま**登録する
   (秘密の値ではない。Settings → Secrets and variables → Actions → **Variables** でもよい):

   ```bash
   gh variable set MSSTORE_IDENTITY_NAME          --body "<Package/Identity/Name>"
   gh variable set MSSTORE_PUBLISHER              --body "<Package/Identity/Publisher (CN=...)>"
   gh variable set MSSTORE_PUBLISHER_DISPLAY_NAME --body "<Package/Properties/PublisherDisplayName>"
   ```

3 つとも登録するまでは、仮の ID の `-TEST` 付きパッケージができる (動作確認用。Store には出せない)。

## 2. 毎回: パッケージを作る

1. `CMakeLists.txt` の `project(Utawave VERSION …)` を上げる。Store には**前回より大きいバージョン**しか出せない。
   4 桁目は Store の予約なので `1.2.0` → `1.2.0.0` のように自動で 0 が付く。
2. Actions → **Store Package (Windows MSIX)** → Run workflow。
3. できたもの:
   - `Utawave-<ver>-Store` … **提出する MSIX**
   - `Utawave-<ver>-Store-virtualized` … `unvirtualizedResources` が断られた時の予備
   - `Utawave-<ver>-Store-pdb` … クラッシュ解決用。`Symbols/Utawave-<ver>-Store-Windows-x64/` へ保管する
   - `install-test` … 起動確認の記録 (画面写真・審査前チェックの結果)

審査前チェック (Windows App Certification Kit) は総合で合格する。個別には `Blocked executables` だけが FAIL になるが、
「他のプログラムを起動する機能を含む」という指摘 (プラグインスキャン用の子プロセスやブラウザを開く処理) で、総合結果には影響しない。

## 3. 毎回: 実機で確認する

GitHub 上では音の出る機器も VST も無いので、次は Windows 11 の実機で見る。ASIO は、普通の (Intel / AMD の) PC で確かめる。

未署名の MSIX はそのままではインストールできないので、次の 4 つを同じフォルダに置いて使う。

| ファイル | 役割 |
|---|---|
| `Utawave-<ver>-Store.msix` | 試すパッケージ (予備の方を試す時は、その MSIX を `install-for-test.bat` へドラッグする) |
| `installer/msix/install-for-test.bat` | ダブルクリックで、写しに署名 → インストール → 起動 (途中で管理者の許可を 1 回求める) |
| `installer/msix/remove-for-test.bat` | ダブルクリックで、試した版と証明書を片付ける。**Store から入れる前に必ず行う** |
| `installer/msix/install-for-test.ps1` | 上の 2 つの中身 |

署名するのは写しなので、提出する MSIX は変わらない。設定は zip / Setup.exe 版と同じ場所 (`%APPDATA%\Utawave`) を使う。

Store を通して確かめたい時は、Partner Center の**パッケージ フライト** (指定した人だけに配る仕組み) もある。

- [ ] 録音: 標準ドライバ (初回にマイクの許可が出たら許可) と ASIO の両方
- [ ] VST3 のスキャン・起動・音・画面。認証が要るプラグインが認証済みのまま使える
- [ ] ARA (Melodyne 等) の読み込みと保存
- [ ] zip / Setup.exe 版で作ったプロジェクト・設定がそのまま使える
- [ ] ヘルプ →「使い方ドキュメント...」がブラウザで開く
- [ ] アプリ音声の取り込み・配信ミラー出力
- [ ] 起動画面に更新通知が出ない

## 4. 提出する (Partner Center)

| 項目 | 入れる内容 |
|---|---|
| 価格 | 無料 |
| カテゴリ | ミュージック |
| プライバシー ポリシー | `https://utawave.com/privacy.html` (ほかの言語のページは `/en/`・`/zh-Hans/`・`/zh-Hant/`・`/ko/` の下に同じ名前である)。**必須** |
| Web サイト / サポート | `https://utawave.com/` / 公式サイトの問い合わせ用アドレス |
| ライセンス条項 | `GNU Affero General Public License v3.0 or later. https://github.com/AsteroidApp-hub/Utawave/blob/main/LICENSE` (空欄だと Microsoft の標準条項になり、AGPL と食い違う) |
| 年齢区分 | 質問票に答える (暴力・課金・利用者同士のやり取り等はなし) |
| スクリーンショット | PNG・1366×768 以上を 1 枚以上 (4 枚以上を推奨)。Windows 版の画面を使う。5 言語 × 5 枚を GitHub の `store-pictures.yml` (手動) で撮れる |
| ロゴ | 300×300 の PNG (1:1 アプリ タイル アイコン)。`installer/msix/store-listing/icon_300.png` |
| システム要件 | メモリ 4GB (推奨 8GB)・マイク |

### 制限付き機能の理由 (Submission options → Restricted capabilities)

**runFullTrust**

> Utawave is an existing Win32 (C++) digital audio workstation packaged as MSIX. It needs full trust to use low-latency audio drivers (WASAPI/ASIO) and to load VST3 audio plug-ins that the user has already installed in the standard system folder (C:\Program Files\Common Files\VST3).

**unvirtualizedResources**

> Utawave hosts third-party VST3 audio plug-ins that the user has installed separately. These plug-ins run inside our process and store their license activation, presets and settings under AppData and HKCU, where the same plug-ins running in other audio applications, and the vendors' own license managers, expect to find them. With write virtualization enabled, a plug-in activated or a preset saved inside Utawave is invisible to those applications and is deleted when Utawave is uninstalled, so users would lose data that belongs to other products. Utawave itself only writes its own settings to %APPDATA%\Utawave and does not modify any other application's data.

### 審査担当者へのメモ (Notes for certification)

> No account or sign-in is required. To try the app: launch it, create a new project from the start screen, add an audio track, arm it with the "R" button and press R to record from the microphone, then press Space to play back. No VST3 plug-ins are bundled or downloaded; the app only loads plug-ins the user has already installed. The start screen shows a clearly labelled announcement/ad panel loaded from our own website (text and images only), which can be turned off in Preferences. The donation link in the Help menu opens an external Stripe page in the browser; donors receive nothing in return and no feature is locked. Source code: https://github.com/AsteroidApp-hub/Utawave

### 掲載文の下書き

**日本語**

> 歌い手（ボーカルカバー投稿者）のための、録音に特化した無料の DAW です。
>
> オケを読み込んで、歌を録って、テイクを選んで、書き出す。歌の録音に必要な機能をひとつの画面にまとめました。
>
> ・マルチトラック録音（パンチイン、ループ録音、複数トラックの同時録音）
> ・テイクの比較と、良い部分だけの採用
> ・波形編集（分割、フェード、クロスフェード、無音カット、キー変更）
> ・EQ、コンプ、ディエッサー、リバーブなどの内蔵エフェクト
> ・お持ちの VST3 プラグインを使用可能
> ・MIDI トラックとピアノロール
> ・WAV / AIFF / MP3 で書き出し
>
> オープンソース（AGPL v3）で開発しています。

**English**

> A free, recording-focused DAW for singers and vocal-cover artists.
>
> Load your backing track, record your vocals, pick the best takes and export, all on one screen.
>
> • Multitrack recording with punch-in, loop recording and simultaneous tracks
> • Compare takes and keep only the best parts
> • Waveform editing: split, fade, crossfade, strip silence, key change
> • Built-in EQ, compressor, de-esser, reverb and more
> • Use the VST3 plug-ins you already own
> • MIDI tracks with a piano roll
> • Export to WAV, AIFF and MP3
>
> Open source under the AGPL v3.

**簡体字中国語 (中文(简体))**

> 一款面向歌手与翻唱创作者、专注录音的免费 DAW。
>
> 导入伴奏、录制人声、挑选最好的 take，然后导出。录歌需要的功能，都集中在一个界面里。
>
> ・多轨录音（插入录音、循环录音、多条轨道同时录音）
> ・比较多个 take，只采用唱得好的部分
> ・波形编辑（分割、淡入淡出、交叉淡化、删除静音区间、变调）
> ・内置 EQ、压缩器、齿音消除、混响等效果器
> ・可使用您已有的 VST3 插件
> ・MIDI 轨道与钢琴卷帘
> ・导出为 WAV / AIFF / MP3
>
> 以开源方式开发（AGPL v3）。

**繁体字中国語 (中文(繁體))**

> 專為歌手與翻唱創作者打造、以錄音為核心的免費 DAW。
>
> 匯入伴奏、錄下歌聲、挑選最好的 Take，然後匯出。錄歌需要的功能，都集中在同一個畫面。
>
> ・多軌錄音（插入錄音 Punch-In、循環錄音、多個軌道同時錄音）
> ・比較多個 Take，只採用唱得好的部分
> ・波形編輯（分割、淡入淡出、交叉淡化、去除靜音段、變調）
> ・內建 EQ、壓縮器、齒音消除、殘響等效果器
> ・可使用您已有的 VST3 外掛
> ・MIDI 軌道與鋼琴捲簾
> ・匯出為 WAV / AIFF / MP3
>
> 以開放原始碼方式開發（AGPL v3）。

**韓国語 (한국어)**

> 커버 가수와 노래 커버 제작자를 위한 무료 녹음 특화 DAW입니다.
>
> 반주(MR)를 불러와 노래를 녹음하고, 좋은 테이크를 골라 내보내세요. 노래 녹음에 필요한 기능을 한 화면에 모았습니다.
>
> ・멀티트랙 녹음 (펀치인, 루프 녹음, 여러 트랙 동시 녹음)
> ・테이크를 비교하고 좋은 부분만 채택
> ・파형 편집 (분할, 페이드, 크로스페이드, 무음 구간 자르기, 키 변경)
> ・EQ, 컴프레서, 디에서, 리버브 등 내장 이펙트
> ・가지고 있는 VST3 플러그인 사용 가능
> ・MIDI 트랙과 피아노 롤
> ・WAV / AIFF / MP3로 내보내기
>
> 오픈 소스(AGPL v3)로 개발하고 있습니다.

---

## 5. 公開後

- 公式サイトのダウンロードページに Store へのリンクを足す (`https://apps.microsoft.com/detail/<Store ID>`)。
- クラッシュ報告に `channel: microsoft-store` があれば、Store 版の PDB で解決する。

## 参考 (Microsoft の資料)

- [Store のポリシー](https://learn.microsoft.com/en-us/windows/apps/publish/store-policies)
- [パッケージの条件](https://learn.microsoft.com/en-us/windows/apps/publish/publish-your-app/msix/app-package-requirements)
- [書き込みの隔離とその切り方](https://learn.microsoft.com/en-us/windows/msix/desktop/flexible-virtualization)
- [権限の一覧](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/app-capability-declarations)
- [製品 ID の見方](https://learn.microsoft.com/en-us/windows/apps/publish/view-app-identity-details)
