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

## 開始玩之前，要先準備兩樣東西

缺一樣就無法進入遊戲。

1. **遊戲 ROM**：Street Fighter II' Champion Edition（World 920513），檔名 `sf2ce.zip`，不用解壓縮。請使用自己擁有的 ROM，這裡不提供，也請不要來信索取。
2. **SF2HD v1.0.7**：原作者 Alex Cruz 免費發布的 Windows 版，高解析畫面與新配樂都在裡面。下載 `SF2HD-v1.0.7.zip` 後要先解壓縮，Mac 版只會用到裡面的素材。已經有 v1.0.6 的也可以用。
   - 作者的 YouTube 頻道：[Sonido Descriptivo](https://www.youtube.com/@sonidodescriptivo4560)
   - 作者公布的下載位置：[MEGA](https://mega.nz/folder/f0UEkDoD#3kJDFucRik8XZKWH4Uv7lQ)

下載位置如果失效，請到作者頻道的影片說明找最新連結。

這個 Mac 版是依照 v1.0.6 製作的，搭配 v1.0.7 也能玩，但 v1.0.7 新增的 3D 場景、第二回合變化、連段計數和新版血條介面，Mac 版還沒有。

## 下載與安裝

到 [Releases](../../releases) 下載 `SF2HD-v0.3.0-macOS.dmg`。

1. 把 SF2HD 拖到「應用程式」。
2. 第一次打開會被 macOS 擋下，因為沒有向 Apple 付費認證。到「系統設定 → 隱私權與安全性」往下找到 SF2HD，按「強制打開」。
3. 程式會請你選擇 `sf2ce.zip` 與解壓縮後的 `SF2HD` 資料夾（選最外層那個），選一次就會記住。

## 原始碼

放在 [`source`](source) 資料夾，編譯方法見 [`source/BUILD.md`](source/BUILD.md)。

## 致謝與授權

- SF2HD：[Alex Cruz](https://www.youtube.com/@sonidodescriptivo4560)；訓練模式：Ulgrot
- 模擬核心：修改過的 FinalBurn Neo，授權全文見 [`FBNeo-license.txt`](FBNeo-license.txt)
- 免費的非官方同人作品，不可販售，也不接受贊助
- Street Fighter II、角色與標誌屬於 Capcom。本專案與 Capcom、Fightcade、FinalBurn Neo 都沒有關係
