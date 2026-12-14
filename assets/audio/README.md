# 虛擬 7.1 雙耳濾波器

`kemar-7.1-v2.bin` 包含五階高度、兩套實測耳廓的濾波器。高度依 0°、−10°、−20°、+10°、+20° 排列，每階先放標準耳廓，再放大耳廓。DB-061 為標準耳廓，DB-065 為大耳廓。每套依 FL、FR、FC、BL、BR、SL、SR 排列，每個方向各存左右耳 576 點、48 kHz 的浮點脈衝響應。LFE 由播放引擎獨立處理。

量測資料來自 Bill Gardner 與 Keith Martin 的 *HRTF Measurements of a KEMAR Dummy-Head Microphone*，Copyright © 1994 MIT Media Laboratory，依其條款引用作者。保留兩個耳廓的獨立頻譜、前後方向實測差異與雙耳到達時間差。擴散場均衡、共用時間原點及有限長度重取樣由產生器執行。 [MIT KEMAR 量測與使用條款](https://sound.media.mit.edu/resources/KEMAR.html)

```sh
python3 scripts/build-spatial-hrir.py full.zip assets/audio/kemar-7.1-v2.bin
```

需要 NumPy。產生器會驗證 MIT 原始封存檔的 SHA-256。

## 聲場高度

在「3D 空間音訊與 HRTF 測試」選擇聲場高度。五階由高到低依序為「高、稍高、標準、稍低、低」。若聽起來高於視線，可從「稍低」開始。系統會在目前帳號的 `~/.local/share/agenticos/spatial-elevation` 保存角度。預設為「標準」。變更後重新開啟媒體，讓新串流載入對應的量測。低頻聲道沒有方向，不隨高度改變。

```sh
agenticos --audio-spatial elevation 稍低
agenticos --local-tool spatial_elevation '{"degrees":"current"}'
agenticos --local-tool spatial_elevation '{"degrees":"標準"}'
```

本機 MCP 使用同名工具 `spatial_elevation`。傳入字串 `current` 可查詢，寫入時可用「高、稍高、標準、稍低、低」，也可沿用原本的角度值。回覆中的 `label` 是目前的名稱，`elevation` 是角度。

## 多聲道測試樣品

三個外部測試音來自 SpeakerEject，依 CC BY 4.0 授權使用。AgenticOS 將樣品解碼為 16 位元、48 kHz PCM 後無損壓縮。5.1 低頻樣品的空白側方聲道補零，以共用八聲道處理鏈。試聽時才套用使用者所選的雙耳 HRTF。 [SpeakerEject 樣品、作者及校驗碼](https://speakereject.com/surround-sound-test/) · [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)

| 樣品 | 原始格式 | 用途 |
| --- | --- | --- |
| `speaker-eject-tone.pcm.z` | 7.1 WAV，16 秒 | 依序用純音檢查八個聲道 |
| `speaker-eject-voice.pcm.z` | 7.1 FLAC，24 秒 | 口述聲道名稱，接著播放識別音 |
| `speaker-eject-bass.pcm.z` | 5.1 WAV，8 秒 | 比較 LFE 與前方左右聲道的 50 Hz 低頻 |

以 `python3 scripts/pack-spatial-test-audio.py 原始下載目錄 assets/audio` 重新產生。需要 FFmpeg 與 NumPy。

## 3D 聆聽者模型

`listener-head.mesh.z` 改編自 Lee Perry-Smith（Infinite-Realities）的 3D 頭部掃描，使用 CC BY 3.0。來源為 Three.js r169 範例。AgenticOS 簡化幾何、重設比例與光照，並加入原生場景耳機。可用 `python3 scripts/pack-spatial-head.py LeePerrySmith.glb assets/audio/listener-head.mesh.z` 重建。 [原作者與授權](https://github.com/keijiro/InfiniteScan) · [模型來源](https://github.com/mrdoob/three.js/tree/r169/examples/models/gltf/LeePerrySmith) · [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)
