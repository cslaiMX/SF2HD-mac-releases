# SF2HD for macOS（非官方移植）

把愛好者作品 **SF2HD v1.0.6**（作者 Alex Cruz）移植成 Mac 原生程式，用 Metal 重做動態光影。

![十二位角色與場景](images/overview.jpg)

## 光影：關與開

| Ryu | Bison |
|---|---|
| ![Ryu 場景](images/light-ryu.jpg) | ![Bison 場景](images/light-bison.jpg) |

## 功能

- 十二個對戰場景與三個獎勵關卡都有動態光影，隨時可以開關（預設 `G` 鍵）
- 訓練模式：顯示按鍵、連段與傷害（預設 `T` 切換、`R` 重設位置）
- 支援 Xbox 手把，鍵盤與手把都能自訂按鍵
- 新曲與原曲可切換
- Apple 晶片與 Intel 都能用，需要 macOS 14 以上

| 獎勵關卡 | 訓練模式 |
|---|---|
| ![獎勵關卡](images/bonus.jpg) | ![訓練模式](images/training.jpg) |

## iPhone 與 iPad

觸控版有一鍵必殺技。這兩個版本只展示畫面，不提供下載。

| iPhone Duo | iPad Pro |
|---|---|
| ![iPhone Duo](images/iphone-duo.jpg) | ![iPad Pro](images/ipad.jpg) |

## 下載與安裝

到 [Releases](../../releases) 下載 `SF2HD-v0.3.0-macOS.dmg`。

1. 把 SF2HD 拖到「應用程式」。
2. 第一次打開會被 macOS 擋下，因為沒有向 Apple 付費認證。到「系統設定 → 隱私權與安全性」往下找到 SF2HD，按「強制打開」。
3. 程式會請你選擇自己的 ROM（World 920513）與 SF2HD v1.0.6 的資料夾，選一次就會記住。

**這裡不提供遊戲 ROM，也不提供高解析素材，請不要來信索取。**

## 原始碼

放在 [`source`](source) 資料夾，編譯方法見 [`source/BUILD.md`](source/BUILD.md)。

## 致謝與授權

- SF2HD：Alex Cruz；訓練模式：Ulgrot
- 模擬核心：修改過的 FinalBurn Neo，授權全文見 [`FBNeo-license.txt`](FBNeo-license.txt)
- 免費的非官方同人作品，不可販售，也不接受贊助
- Street Fighter II、角色與標誌屬於 Capcom。本專案與 Capcom、Fightcade、FinalBurn Neo 都沒有關係
