# DOSBoxXW10M

DOSBox-X のエミュレーションコアを Windows 10 Mobile / UWP 向けに移植したアプリです。
上流のフロントエンドではなく、UWP 用に自作したフロントエンド（XAML + C++/CX）でコアを動かします。

## 動作環境

- Windows 10 Mobile（NuAns NEO で動作確認）
- Windows 10 デスクトップ（x86 / x64、開発・テスト用）
- Visual Studio 2019、Windows 10 SDK 10.0.19041.0（最小バージョン 10.0.10586.0）

## 主な機能

- DOSBox-X コアによる DOS / Windows 3.1 / Windows 95 の実行
- PC-98 互換モード（FreeDOS(98) 起動確認済み）
- DOS/V モード
- JIT（dynamic_rec）対応。`codeGeneration` 制限付き機能を使うため、サイドロード／開発者モードでの利用を想定
- ディスクイメージのマウント・作成・入れ替え（FD / HDD / ISO）、フォルダマウント
- クイック起動（exe / com / bat / zip / 7z / iso / img を選んで実行・マウント・ブート）
- 仮想キーボード、フローティング／ドッキング可能なタッチパッド
- XAudio2 によるサウンド（Sound Blaster 16 / Pro 2 / 1.5 切り替え）
- セーブステート（スロット 0–9）
- スクリーンショット、AVI / WAV / MIDI キャプチャ
- 設定ツール（dosbox-x.conf の編集）、テーマ（ダーク／ライト／ハイコントラスト）
- UI 言語切り替え（日本語／英語）

## ビルド

1. `DOSBoxXW10M.sln` を Visual Studio 2019 で開く
2. 構成を選ぶ（PC テストは x86 Debug、NEO 実機は ARM Release）
3. ビルドして配置

JIT を使う場合は、端末が開発者モード（または Interop Unlock）である必要があります。

## 使い方

- ディスクイメージはアプリの LocalState フォルダ内 `disks\` に置くか、メニューからマウントしてください
- 設定は LocalState の `dosbox-x.conf` に保存されます。`cycles` は `fixed 40000`（x86）／`fixed 20000`（ARM）程度が目安です
- メニューは画面上の「メニュー」ボタンから開きます

## ライセンス

DOSBox-X 本体は GPL-2.0-or-later です。本プロジェクトも GPL-2.0-or-later で公開します。
DOSBox-X の著作権は各作者に帰属します。

- DOSBox-X: https://github.com/joncampbell123/dosbox-x
