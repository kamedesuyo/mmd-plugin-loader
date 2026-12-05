# mmd-plugin-loader

MikuMikuDance (MMD) で **`x64\d3d9.dll` を使う複数プラグインを、`x64\plugins\` に入れるだけで自動共存** させる共通プラグインローダーです。  
`mmd-turbo` や `mmd-frame-drop` などをリネーム設定や手動チェーンなしで一緒に使えます。

## ダウンロード

👉 **[Releases ページから最新の ZIP をダウンロード](https://github.com/kamedesuyo/mmd-plugin-loader/releases/latest)**

※ZIP を解凍すると、ビルド済みの `x64\d3d9.dll` と設定ファイルが入っています。

## 動作環境

- **MikuMikuDance v9.32 (64bit 版)**
- **MMEffect v0.37 (64bit 版)**
- `MMDModern`（`dsound.dll`）は**必須ではありません**（入っていない環境でもそのまま動作し、入っている環境でも干渉せず共存できます）

## 導入方法

※導入前に、念のため既存の MMD フォルダ（特に `x64\d3d9.dll`）のバックアップをおすすめします。

1. Releases から `mmd-plugin-loader-v1.0.0.zip` をダウンロードして解凍します。
2. 解凍した中身を、`MikuMikuDance.exe` があるフォルダへコピーします。
3. `x64\plugins\` フォルダの中に、使いたい対応プラグイン（例: `mmd-turbo.dll`、`mmd-frame-drop.dll`）を入れます。
4. いつも通り `MikuMikuDance.exe` を起動します。上部メニューバーに **`ﾌﾟﾗｸﾞｲﾝ(G)`** が追加され、「プラグイン一覧…」「プラグイン再読み込み」「プラグインフォルダを開く」が使えるようになります。

### 導入後のフォルダ構成イメージ

```text
MikuMikuDance_v932x64/
├── MikuMikuDance.exe
├── d3d9.dll                 ← MME の d3d9.dll（そのまま残す）
├── MMEffect.dll
├── MMD_Plugins.ini          ← 任意（設定を変えたい場合のみ）
└── x64/
    ├── d3d9.dll             ← ★このローダーの d3d9.dll を配置
    └── plugins/
        ├── mmd-turbo.dll        ← 使いたいプラグインを入れる
        └── mmd-frame-drop.dll   ← 何個でも追加 OK
```

## 設定 (`MMD_Plugins.ini`)

初期設定のままでもそのまま動作します。挙動を変えたい場合のみ `MMD_Plugins.ini` を編集してください。

- `[General]`
  - `Enable=1` : ローダー全体の ON/OFF（`0` でバイパス）
  - `PluginsDir=plugins` : プラグインフォルダ名
  - `BackendD3D9=` : DXVK などの別 `d3d9.dll` を最後に繋ぎたい場合に指定（空欄で Windows 標準 `System32\d3d9.dll`）
  - `Log=0` : `1` にすると読み込んだプラグインと接続順を `MMD_Plugins.log` に出力
  - `SafeShutdown=1` : MMD 終了時の D3D9 ドライバデッドロック（プロセス残り）を防止します（既定 ON 推奨）
- `[Disabled]`
  - `mmd-frame-drop.dll=1` のように書くと、ファイルを消さずに一時無効化できます
- `[Priority]`
  - `プラグイン名.dll=数値` で読み込み順（小さいほど外側＝MME 側）を上書きできます

### すでに DXVK などの `x64\d3d9.dll` を使っている場合
既存の `x64\d3d9.dll` を `x64\d3d9_dxvk.dll` のようにリネームし、本ローダーの `x64\d3d9.dll` を配置したうえで `MMD_Plugins.ini` に `BackendD3D9=d3d9_dxvk.dll` と書くと、DXVK と各種プラグインをそのまま併用できます。

## アンインストール方法

`x64\d3d9.dll`、`x64\plugins\`、`MMD_Plugins.ini`（および生成された `MMD_Plugins.log`）を削除し、必要に応じてバックアップしていた元の `x64\d3d9.dll` を戻してください。

## 利用規約・免責事項

- **動画・静止画・配信等での利用**: 商用・非商用を問わず自由にご利用いただけます。クレジット表記・コンテンツツリー登録は任意です（記載いただけると嬉しいです）。
- **改変・ビルド**: ソースコードは MIT License に従い、改変・再ビルド可能です。
- **再配布**: 配布バイナリの無断再配布・自作発言はご遠慮ください。紹介いただく際は配布元リンクをご案内ください。
- **禁止事項**: 公序良俗に反する利用、他者への誹謗中傷、政治・宗教プロパガンダ目的での利用はご遠慮ください。
- **免責事項**: 本ツールの使用によって生じたいかなる損害・データ破損等についても、作者は一切の責任を負いません。必ずバックアップを取ったうえで自己責任にてご利用ください。

## 配布者・連絡先

- かめのこ（[@Kamenoko_MMD](https://x.com/Kamenoko_MMD)）
- 不具合報告の際は、MMD / MME のバージョン、併用プラグイン、`MMD_Plugins.log`（`Log=1` 時）を添えてご連絡ください。

---

## 開発者向け情報

### 1 バイナリ両対応プラグインの作り方

`include/mmd_d3d9_plugin.h`（純 C ABI / コンパイラ非依存）の 2 関数をエクスポートするだけで、**単体 `x64\d3d9.dll` 配置と `x64\plugins\*.dll` 配置の両方に対応**できます。

- `MmdD3D9Plugin_Query(MmdD3D9PluginInfo *info)`: プラグイン名・バージョン・優先度（推奨: `100`=最適化フィルタ、`500`=描画プラグイン、`900`=バックエンド系）を返却
- `MmdD3D9Plugin_SetNext(HMODULE nextD3D9)`: ローダーから次段の `d3d9.dll` を受け取る（未呼出時は `System32\d3d9.dll` へフォールバック）
- `MmdD3D9Plugin_OnLoad(HMODULE loaderModule)`: D3D9 をラップしない UI・ユーティリティ系 DLL 向けの初期化フック

### ビルド・テスト

MinGW-w64 x64 (`g++`) と PowerShell で実行します。

```powershell
.\build.ps1 -Test
```
