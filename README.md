# QianZou · 前奏

[English](#english) · [繁體中文](#繁體中文)

## English

### Overview

QianZou prepares multitrack recording sessions for a digital audio workstation (DAW). Choose a library, open a session, analyse the tracks, then review the proposed edits before rendering to a separate folder. The original recordings stay in the library.

### Features

- Scan folders, ZIP archives and, with an installed 7-Zip executable, 7z and RAR archives. Inspect sample and true peaks, RMS, LUFS, noise, hum, clipping, stereo relationships and duplicate recordings.
- Classify instruments from filenames and personal aliases. Optional local YAMNet weights add suggestions by sound. The source distribution includes `tools/convert_yamnet.py` for converting an official SavedModel with TensorFlow and NumPy. QianZou does not download models.
- Review detected tempo, metre, key and sections alongside session notes. Audition Align, filters, Gate, EQ, Resonance control, De-esser, Plosive reduction, Bleed reduction, Strip silence, Leveler, Clipper and gain changes.
- Audition tracks together in the Mixer. Compare processing with Gain match, adjust Width on parallel copies, and build an FX chain with Emphasis, built-in Saturation or an isolated VST3 host. Saturation sweet spot measures a suggested drive level.
- Set output names and formats, render WAV audio and DAW projects, and export markers, drum MIDI, a click and reports. The Rough mix uses the rendered tracks. A new render can update only changed tracks.
- Choose from four themes, set instrument colours and use English, Spanish or Traditional Chinese. Session choices are saved locally.

### Download and install

Choose your OS and processor on the [releases page](https://github.com/StudioTian/QianZou/releases). Each filename includes its version, platform, architecture and package type. Compare its SHA-256 digest with `SHA256SUMS.txt` in the release.

| Platform | Portable | Installer |
|---|---|---|
| Windows x64 / ARM64 | Extract the ZIP. Keep both plugin helpers beside `QianZou.exe`. | Run the Setup executable for a per-user installation, Start menu shortcut and uninstaller. |
| macOS 11+ Intel / Apple silicon | Unzip the app. Choose `x64` for Intel or `arm64` for Apple silicon. | Open the DMG and drag QianZou to Applications. |
| Linux x64 / ARM64 | Run `chmod +x` on the AppImage, then launch it. | Install the downloaded file with `sudo apt install ./<file>.deb` or `sudo dnf install ./<file>.rpm`. |

<!-- alpha-notes -->
**Alpha release.** Windows builds are unsigned and may trigger SmartScreen. Default macOS builds are ad-hoc signed and may trigger Gatekeeper. After verifying the download, use right-click → Open or approve the app in Privacy & Security if macOS requires it. Native DAW imports, third-party plugin editors, real-model classification accuracy and live AI providers require independent verification.
<!-- end-alpha-notes -->

### Build from source

Use CMake 3.22+, Ninja and a C++20 compiler. For offline builds, place JUCE 8.0.15 in `external/JUCE`, which Git ignores. Otherwise CMake fetches that release.

**Windows:** Install the Visual Studio C++ Build Tools, Windows SDK and toolset for the target CPU. From PowerShell run:

~~~powershell
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1
.\build\qianzou_tests.exe
.\build\qianzou_snapshot.exe build\snapshots
powershell -NoProfile -ExecutionPolicy Bypass -File package.ps1 -SkipBuild
~~~

The default target is x64. On native ARM64, pass `-Arch arm64` to both scripts and use `build/windows-arm64` for the executables. Inno Setup 6 creates the installer when available. Use `-RequireInstaller` to require it.

**macOS:** Install Xcode Command Line Tools, CMake and Ninja. On Apple silicon run:

~~~sh
bash scripts/build.sh arm64
build/macos-arm64/qianzou_tests
build/macos-arm64/qianzou_snapshot build/snapshots
bash scripts/package-macos.sh arm64
~~~

Use `x64` for the Intel target. Run tests on the native architecture.

**Linux:** On Ubuntu 22.04 install the build and test packages, then build on the target CPU:

~~~sh
sudo apt install build-essential git cmake ninja-build pkg-config libasound2-dev libfreetype6-dev libfontconfig1-dev libx11-dev libxext-dev libxinerama-dev libxrandr-dev libxcursor-dev libxcomposite-dev libgl1-mesa-dev libcurl4-openssl-dev libsecret-1-dev fonts-noto-cjk fonts-noto-core xvfb xauth
bash scripts/build.sh
xvfb-run -a build/linux-x64/qianzou_tests
xvfb-run -a build/linux-x64/qianzou_snapshot build/snapshots
~~~

On ARM64 use `build/linux-arm64`. Packaging also requires linuxdeploy on PATH, rpm, dpkg-dev, patchelf and desktop-file-utils. Run `bash scripts/package-linux.sh`. Packages go in `dist/`. The snapshot tool renders 37 off-screen images from a synthetic session without opening an audio device.

### Release process

Update the project version in `CMakeLists.txt` and the prerelease suffix in `cmake/Version.cmake`. Leave the suffix empty for a stable release. Run `cmake -P cmake/Version.cmake`, commit the changes and push a tag consisting of `v` plus the exact output, for example `v0.1.0-alpha.1`. The release workflow checks the tag, packages six variants and publishes fourteen downloads with checksums. An existing tag can also be selected in **Run workflow**. Alpha, beta and rc tags create prereleases.

macOS signing and notarization are optional. Configure the repository secrets `MACOS_CERT_P12` (base64), `MACOS_CERT_PASSWORD`, `APPLE_ID`, `APPLE_TEAM_ID` and `APPLE_APP_PASSWORD` for Developer ID signing. The default path requires no signing secrets.

### Privacy and AI keys

Settings, analysis cache, session state and optional models live in `~/.qianzou` (`%USERPROFILE%\.qianzou` on Windows). AI is off by default. Enabling it requires your own provider key. Review the exact request before sending measurements, track names and types, warnings, planned settings or Notes. Audio stays on your computer. You select proposed edits before applying them. Generated client messages are editable and are never sent automatically.

Windows protects keys with DPAPI and Credential Manager. macOS uses Keychain. Linux uses Secret Service when built with libsecret, otherwise keys last only for the current session.

### License and source

Copyright (C) 2026 StudioTian

QianZou is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.

QianZou is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Affero General Public License for more details.

You should have received a copy of the GNU Affero General Public License along with QianZou. If not, see <https://www.gnu.org/licenses/>. [License text](LICENSE) · [Corresponding source](https://github.com/StudioTian/QianZou). Release tags identify the source for each build. Packages include third-party notices in `NOTICES.txt`.

## 繁體中文

### 簡介

前奏（QianZou）用來整理多軌錄音，方便匯入數位音訊工作站（DAW）。選取音軌庫並開啟錄音專案，分析後可逐軌檢查建議的處理，再將結果算繪到另一個資料夾。原始錄音會保留在音軌庫中。

### 功能

- 掃描資料夾和 ZIP 壓縮檔；安裝 7-Zip 後也能開啟 7z 和 RAR。可檢視取樣峰值、真峰值、RMS、LUFS、底噪、電源嗡聲、削波、立體聲聲道關係及重複錄音。
- 依檔名與自訂別名辨識樂器。也可使用本機 YAMNet 權重取得聲音分類建議。原始碼中的 `tools/convert_yamnet.py` 可搭配 TensorFlow 與 NumPy 轉換官方 SavedModel。前奏不會自行下載模型。
- 對照錄音備註，檢查偵測出的速度、拍號、調性與段落。可試聽對齊、濾波、噪音門、等化器、共振抑制、去齒音、去噴麥、去漏音、去除靜音、調平器、削峰器與增益調整的效果。
- 在混音器中同時試聽多條音軌，以音量匹配比較處理前後的差異，調整平行軌的寬度。效果器串接支援強調、內建飽和器及獨立程序託管的 VST3 外掛。飽和甜蜜點功能會量測並建議驅動量。
- 設定輸出檔名與格式，算繪 WAV 與 DAW 專案，匯出段落標記、鼓組 MIDI、節拍軌與報告。粗混使用已算繪的音軌；再次算繪時可只更新有變動的軌道。
- 提供四種佈景主題、自訂樂器顏色及英文、西班牙文、繁體中文介面。專案設定儲存在本機。

### 下載與安裝

在[發行頁面](https://github.com/StudioTian/QianZou/releases)選擇作業系統與處理器架構。檔名包含版本、平台、架構和套件類型。請將下載檔的 SHA-256 雜湊值與同一版本的 `SHA256SUMS.txt` 比對。

| 平台 | 可攜版 | 安裝版 |
|---|---|---|
| Windows x64／ARM64 | 解壓縮 ZIP，將兩個外掛輔助程式保留在 `QianZou.exe` 旁。 | 執行 Setup，為目前使用者安裝程式、開始功能表捷徑與解除安裝程式。 |
| macOS 11 以上，Intel／Apple 晶片 | 解壓縮應用程式。Intel 選 `x64`，Apple 晶片選 `arm64`。 | 開啟 DMG，將前奏拖入「應用程式」。 |
| Linux x64／ARM64 | 用 `chmod +x` 賦予 AppImage 執行權限後開啟。 | 使用 `sudo apt install ./<檔名>.deb` 或 `sudo dnf install ./<檔名>.rpm` 安裝下載檔。 |

**Alpha 測試版。** Windows 版本未簽章，可能觸發 SmartScreen。macOS 預設採臨時簽章，可能觸發 Gatekeeper。確認下載檔雜湊值後，若系統要求，請按右鍵選「打開」，或在「隱私權與安全性」中核准。各 DAW 的實際匯入結果、第三方外掛編輯視窗、正式模型的分類準確度，以及 AI 供應商的連線行為，仍待獨立驗證。

### 從原始碼建置

需要 CMake 3.22 以上、Ninja 和支援 C++20 的編譯器。離線建置時，請將 JUCE 8.0.15 放在 Git 忽略的 `external/JUCE`；若未放置，CMake 會擷取該版本。

**Windows：** 安裝 Visual Studio C++ 建置工具、Windows SDK 與目標架構的工具組，在 PowerShell 執行：

~~~powershell
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1
.\build\qianzou_tests.exe
.\build\qianzou_snapshot.exe build\snapshots
powershell -NoProfile -ExecutionPolicy Bypass -File package.ps1 -SkipBuild
~~~

預設為 x64。原生 ARM64 環境請替兩個腳本加上 `-Arch arm64`，並從 `build/windows-arm64` 執行程式。若已安裝 Inno Setup 6，腳本也會產生安裝程式；加上 `-RequireInstaller` 可將安裝程式列為必要產物。

**macOS：** 安裝 Xcode 命令列工具、CMake 與 Ninja。在 Apple 晶片機器上執行：

~~~sh
bash scripts/build.sh arm64
build/macos-arm64/qianzou_tests
build/macos-arm64/qianzou_snapshot build/snapshots
bash scripts/package-macos.sh arm64
~~~

建置 Intel 版本時請使用 `x64`。測試請在對應架構的機器上執行。

**Linux：** 在 Ubuntu 22.04 安裝以下建置與測試套件，並在目標架構上建置：

~~~sh
sudo apt install build-essential git cmake ninja-build pkg-config libasound2-dev libfreetype6-dev libfontconfig1-dev libx11-dev libxext-dev libxinerama-dev libxrandr-dev libxcursor-dev libxcomposite-dev libgl1-mesa-dev libcurl4-openssl-dev libsecret-1-dev fonts-noto-cjk fonts-noto-core xvfb xauth
bash scripts/build.sh
xvfb-run -a build/linux-x64/qianzou_tests
xvfb-run -a build/linux-x64/qianzou_snapshot build/snapshots
~~~

ARM64 請改用 `build/linux-arm64`。打包時還需要 PATH 中的 linuxdeploy，以及 rpm、dpkg-dev、patchelf、desktop-file-utils。執行 `bash scripts/package-linux.sh` 後，套件會放在 `dist/`。快照工具使用合成錄音在背景繪製 37 張圖片，過程不開啟音訊裝置。

### 發行流程

在 `CMakeLists.txt` 更新專案版本，並在 `cmake/Version.cmake` 更新預發行後綴。正式版請將後綴留白。執行 `cmake -P cmake/Version.cmake`，提交變更後，推送由 `v` 加上完整輸出版本組成的標籤，例如 `v0.1.0-alpha.1`。發行工作流程會檢查標籤，建置六種平台與架構組合，並發布十四個套件及其雜湊值。也可在 **Run workflow** 選擇已有的標籤。Alpha、beta 與 rc 標籤會發布為預發行版。

macOS 簽章與公證為選用功能。若要使用 Developer ID 簽章，請設定儲存庫密鑰 `MACOS_CERT_P12`（base64）、`MACOS_CERT_PASSWORD`、`APPLE_ID`、`APPLE_TEAM_ID` 和 `APPLE_APP_PASSWORD`。預設發行流程不需要簽章密鑰。

### 隱私與 AI 金鑰

設定、分析快取、專案狀態及選用模型皆存於 `~/.qianzou`（Windows 為 `%USERPROFILE%\.qianzou`）。AI 預設關閉，啟用時須提供自己的供應商金鑰。傳送前可檢閱完整請求，內容可含量測值、音軌名稱與類型、警示、預計套用的設定或備註。音訊留在本機。建議的變更由使用者勾選後才套用；草擬給客戶的文字可編輯，且不會自動寄出。

Windows 以 DPAPI 和認證管理員保護金鑰，macOS 使用鑰匙圈。Linux 以 libsecret 建置時使用 Secret Service；未包含 libsecret 的版本僅在本次執行期間將金鑰保留於記憶體。

### 授權與原始碼

Copyright (C) 2026 StudioTian

前奏是自由軟體。您可以依自由軟體基金會發布的 GNU Affero 通用公共授權條款第 3 版，或自行選擇任何較新版本，重新散布或修改本程式（AGPL-3.0-or-later）。

本程式期望能對您有所幫助，但不提供任何擔保，包括對適銷性或特定用途適用性的默示擔保。詳情請見隨附的[授權條款英文全文](LICENSE)；若未收到副本，可至 <https://www.gnu.org/licenses/> 查閱。[對應原始碼](https://github.com/StudioTian/QianZou)可依發行標籤找到各版本。套件內的 `NOTICES.txt` 列出第三方授權聲明。
