# Core2 → CVBS + Sprite + SceneManager + **Audio Task**（No `static`）

この版では、**AUDIO関連処理（I2S出力とPCM生成）を FreeRTOS タスクに分離**しています。

## 構成
- 映像: `M5UnitRCA` (CVBS / NTSC-J) + `M5Canvas` スプライト → `pushSprite()`
- シーン: `SceneManager` が `Scene` を所有・切替・更新・描画
- 音声: `AudioTask` が **I2S1** を初期化し、**別タスク**で連続PCMを生成して出力
  - メインループからはイベント（KICK/SNARE）を **Queue** で送るだけ

## 重要ポイント
- CVBS は内部で **I2S0 + DAC(GPIO26)** を使うため、音声は **I2S1** を使用
- 音声タスクは `xTaskCreatePinnedToCore` で core1 にピン留め（変更可）
- キューが満杯の場合はイベントをドロップ（映像優先）

## I2S配線（外付けDAC）
- BCK = GPIO19
- WS/LRCLK = GPIO33
- DATA = GPIO22

## CVBS配線
- RCA黄（中心） = GPIO26
- シールド = GND

## ビルド
PlatformIO で `core2_cvbs_sprite` を Build/Upload。
