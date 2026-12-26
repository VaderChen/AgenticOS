![AgenticOS logo](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/en/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

Original AgenticOS code is available under the [MIT License](LICENSE). [Third-party components](assets/NOTICE.txt) retain their own licenses.

AgenticOS is a Linux operating system with an AI assistant on its home screen. Tap the microphone to ask a question, or switch to the desktop to continue a conversation, inspect the system or build an app with a keyboard and mouse. The x64 and ARM64 editions share a native desktop and Rust services.

**[Download the installation ISOs](#choose-installation-media)** · [Quick installation](#quick-installation) · [Online updates](#online-updates) · [Desktop and apps](https://vaderchen.github.io/AgenticOS/en/desktop.html) · [Apple app](#apple-app) · [Technical manual (繁體中文)](TECHNICAL.md)

## OTA 0.26.1226 build 0804 · New source layout for the desktop and core services

When building AgenticOS from source, start with `src/lib.rs` to find Rust services. Linux window management now lives in `linux/shell/`, shared controls in `linux/ui/`, and input methods and clipboard support in `linux/input/`.

If your build scripts use the old file paths, check the [technical guide](TECHNICAL.md#linux-桌面原始碼的分組) for the new locations. OTA users can keep their existing settings.

## OTA 0.26.1224 build 0800 · Meal prep and decision matrices

Open Meal Prep in the everyday calculators and adjust the servings for each dish. Shared ingredients are combined, stock is subtracted once, and package sizes determine how many packs to buy. Copy the shopping list when you’re ready.

Compare options with weighted scores and see which thresholds each one misses. You can also compare two tool performance logs. Moving the Dock while dragging a window no longer leaves the window stuck.

## OTA 0.26.1222 build 0800 · Shopping, packing and countdowns

Paste missing ingredients from a scaled recipe into a shopping list and record what you paid. Before a trip, check items off your packing list and see how many days remain.

Combine monthly tables by matching column names. Two new developer tools compare JUnit results across runs and show how much time each Chrome Trace event took.

## OTA 0.26.1220 build 0808 · Taiwanese Mahjong and Contacts

Open Mahjong in Apps to choose your opponents and difficulty or play through eight story challenges. The game uses Taiwanese 16-tile rules, with flower replacements and tai scoring. Turn on hints to see which tile to discard and why.

Search local contacts by name, company, phone or email. Compare fields before merging duplicates. Choosing Write Email opens a draft.

## OTA 0.26.1217 build 1747 · Web search and downloads

Try “Find the official Python tutorial and include the source.” The assistant checks Google first. If no usable results come back, it searches Yahoo! JAPAN and identifies the source. Keep private information out of searches. Search uses your system language, even when you type keywords in another language.

Share a public HTTPS link and ask “Download this PDF as manual.pdf.” Files up to 256 MiB go to `Downloads/AgenticOS` in your home folder. Existing files are preserved and downloads never run automatically. Ask “List network tools” to see available diagnostics.

## OTA 0.26.1217 build 1631 · Daily calculators and PDF zoom

Switch between bill splitting, unit prices, percentages, driving costs, appliance energy use and recipe scaling without losing your inputs. The PDF reader offers fit width, fit page and fixed zoom levels from 25% to 800%. In Files, press `Ctrl+Shift+0` to return to the last tab you used.

## Choose installation media

| Device | Installation method | Size |
| --- | --- | ---: |
| Intel or AMD x64 UEFI PC, or x64 virtual machine | [x64 standard ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1216-build.1741/AgenticOS-X64-standard.iso) | 846.3 MiB |
| ARM64 UEFI virtual machine | [ARM64 standard ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1216-build.1741/AgenticOS-ARM64-standard.iso) | 851.7 MiB |
| Lenovo Tab P10 (root required, for reference only) | [Tablet installation, USB recovery and OTA](ota/README.md) | Varies by board package |
| Apple silicon Mac (macOS 14 or later) | [Apple app prototype (build with Xcode)](#apple-app) | Varies by build |
| iPad (iPadOS 17 or later) | [Apple app prototype (sign and install with Xcode)](#apple-app) | Varies by build |

Both ISOs were tested in matching UEFI virtual machines through the graphical installer. The P10 boots from internal eMMC with a board-specific kernel and boot image.

## Quick installation

Prepare **at least 12 GiB of installation space**. The ISO installs the base system offline. Additional packages install after startup when a network is available. For a virtual machine, attach the matching ISO as an optical disc and create a separate blank virtual disk.

1. Boot the installer in UEFI mode. Under Local administrator, choose the username and password for unlocking the desktop and signing in over SSH.
2. After saving the account, choose OpenAI, Claude or a custom Responses API. Enter the API key, then select a default model. To skip this step, choose Set up later. You can return to System settings → Connectivity → AI provider.
3. Choose whether to install GCC, G++, Rust and Cargo. If you choose to erase a disk, check the target in the confirmation dialog and select Install now. You can also install developer tools later from System settings → System → Developer tools.
4. Remove the installation media when setup finishes. The wizard restarts the system automatically by default. On first boot, the desktop opens Wi-Fi setup if there is no network connection.

To run the Agent locally, skip online provider setup during installation and choose a model from the Local AI dialog on first boot. You can also open System settings → Connectivity → AI provider → Local AI. Choose from Qwen3, Qwen4-35B-A3B and Inkling 2 Mini. Inkling needs about 16.4 GiB of storage for its weights and has a recommended 24 GiB of RAM. The setup dialog shows download and verification progress and activates the model once it is ready. [Model setup and test results](TECHNICAL.md#linux-安裝媒體與套件來源)

Qwen4 and Inkling can reason and answer locally. Generate images with Qwen-Image or Z-Image Turbo. Strata and fast image generation are optional. Fast mode may change image details. See [generation speed and wait times by platform](docs/local-ai/2026-12-12/matched-overview.md).

## Apple App

The AgenticOS Apple app is a development prototype for Apple silicon Macs running macOS 14 or later and iPads running iPadOS 17 or later. Install and launch separate ARM64 Linux desktop environments inside the app, then use a keyboard and mouse, touch, or voice. The app can connect to an OpenAI-compatible Responses API or run GGUF models locally with llama.cpp. [Build instructions, iPad setup and supported features](apple-app/README.en.md)

## System architecture

Linux manages hardware and processes. The native C desktop handles windows, touch and graphics. Rust services manage conversations, AI providers, apps and system tools. Apps can use native controls, WebView or a Vulkan view. The updater selects signed APK packages for the desktop and tools according to the architecture and board. [Architecture, build and verification](TECHNICAL.md) · [Signed version index](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [Third-party notices](assets/NOTICE.txt)

## Online updates

Open Software update from the top-left system menu to check for updates. The signed index lists the five most recent OTA versions, with installation media and packages for each version. [Signed version index](https://backup.mars-cloud.com/apps/agenticos/versions.json)

**0.26.1216 build 1741 · ISO / OTA · Desktop agents, Terminal and Office**

Switch between account, API key and local providers. Office can install conversion tools through Terminal. Open SVGs in the image viewer and PDFs in the standalone reader. A trip cost calculator is included.

In Terminal, ordinary `sudo` commands from the shared `agenticos` account now target root by default. Existing password checks and authorization rules still apply. Verify with `sudo id -u` and expect `0`.

**0.26.1215 build 1740 · OTA · Agent chat and image editing**

Choose an installed model, adjust reasoning effort and paste attachments in desktop chat. Rename or delete conversations from the sidebar menu.

Choose a size in image mode. When editing a picture, use the switches beside Send to preserve the face or pose. New images keep the model and size without inheriting the previous seed or face region.

Install the ARM64 or x64 update in Software Update and restart. The standard ISO remains at build 0612.

**0.26.1215 build 1202 · OTA · YourDesk remote control and spreadsheet forecasts**

YourDesk supports persistent sharing with a preset password. When connecting from a Mac, ⌘C maps to Ctrl+C by default. Streaming prefers HEVC, then H.264 and JPEG, depending on both devices.

[YourDesk open-source project on GitHub](https://github.com/VaderChen/YourDesk)

[Download YourDesk](https://github.com/VaderChen/YourDesk/releases/latest) for Windows (x64 or ARM64, unzip and run) or macOS (Apple silicon, install from the DMG) to connect with AgenticOS. Set a preset password and enable persistent sharing on the device you want to control. Enter its device ID and password on the other device.

Forecast missing values with a linear trend in Sheets or present a range of slides. New apps cover timesheets, bill splitting and working days. Choose a freshwater or marine aquarium as a screen saver. Track Agent plans with `agenticos --plan-status --watch` and find tools by app through local MCP.

Install the ARM64 or x64 update in Software Update and restart. Update the YourDesk engine separately for your architecture. The standard ISO remains at build 0612.

**0.26.1214 build 1729 · OTA · Local models and web chat**

AI provider now separates local chat and image models. Choose one of seven aspect ratios at standard or high resolution. On x64 devices with the web chat service installed, the Local section has separate HTTP and HTTPS switches with startup and runtime status. Prefer HTTPS because HTTP is unencrypted.

Activity Monitor compares active and inactive memory. Agent plans support strict limits, and local MCP clients can check web chat with `chat_web_status`. JSON Tools can reverse records. Table Tools can change case and normalize whitespace.

Install through Software Update and restart on ARM64 or x64. The standard ISO remains at build 0612. Web chat is a separate installation.

**0.26.1214 build 1057 · OTA · Background desktops, calendar and reconciliation**

Press Super + Tab to manage up to eight desktops. In Quick Search, select apps with F6 and press Shift + Enter to launch them on a new background desktop or move a group of open windows there.

Calendar finds free time and Table Tools flags unmatched rows in both tables. Local MCP exposes these actions and background window management to agents. Linux adjusts parallel work in response to CPU throttling.

Install from Software Update on ARM64 or x64 and restart. Standard ISOs remain at build 0612. Rebuild the Apple host app from source for Metal antialiasing when downscaling.

**0.26.1213 build 0958 · OTA · Desktop tools and local MCP**

New apps count text, convert timestamps and convert units. Table Tools can filter, group and sum CSV data. JSON Tools can sort keys and convert JSONL. The development tools now include SVN, diff and patch.

Run `agenticos --local-tool --list` to see available tools. Start `agenticos --mcp` to give trusted agents access to CLI tools and the tools exposed by the unlocked desktop and kernel. [Local tool guide](apps/local-tools/README.md)

The Apple app source includes an updated Metal desktop renderer. On ARM64 and x64, install the OTA in Software Update and restart. Standard ISOs remain at build 0612.

**0.26.1212 build 2113 · OTA**

Agentic Office can export a page range to PDF. Compare cities at a specific time in World Clock, export stopwatch laps as CSV, and restart countdowns.

Filter processes by state in Activity Monitor. In Git diffs, adjust context lines, jump between changes across pages, and copy multiple lines. The CLI and local agents can also query process states and diff statistics.

Install through Software Update and restart. This OTA supports ARM64 and x86‑64. The standard ISO remains at build 0612.

**0.26.1212 build 1729 · Agentic Office**

Open Word documents (DOCX), Excel workbooks (XLSX) and PowerPoint presentations (PPTX) in **Applications → Productivity → Agentic Office**. Save in the original format or choose **File → Export PDF**. Export includes unsaved edits and preserves the source and undo history. Choose a new filename for each PDF.

Documents and slides support 16 highlight colors. Workbooks support formulas, named ranges and multiple sheets. Complex layouts or missing fonts can change how a PDF looks compared with Microsoft Office.

This is a Linux desktop OTA update. The installation ISOs remain at build 0612. After installation, run Software Update and restart. If the document engine or Calc is missing, connect to the internet and run the following command in Terminal.

```sh
sudo -u root /sbin/apk --repository https://dl-cdn.alpinelinux.org/alpine/v3.24/main --repository https://dl-cdn.alpinelinux.org/alpine/v3.24/community --wait 30 add python3 libreoffice-writer libreoffice-impress libreoffice-calc poppler-utils
```

**0.26.1211 build 1846** · The Linux desktop samples MP4 frames directly in Vulkan for wallpaper previews and blur. RTX decoding defaults to low power, with auto boost available in Wallpaper settings.

**0.26.1211 build 1807** · The desktop remembers each app’s window position, size and tile placement. The volume slider has a mute button. Notification Center groups alerts by time and supports unread filtering, clearing and Do Not Disturb. Activity Monitor shows live memory usage, allocation and swap.

The desktop and Rust services show agent tool progress, restore context in long conversations, offer local AI setup on first boot, and show a waiting dialog during shutdown or restart.

x64 and ARM64 use a Linux LTS kernel. Chrome and WebView can run natively on systems that meet the sandbox requirements. Websites reflow when you resize the Chrome window. The P10 currently uses its board-specific kernel and compatibility mode. [Browser tests and performance across all three platforms](TECHNICAL.md#webview-與-chrome-三平台實測)

Once a local model is running, you can enable LAN access under Local AI → External API. Access is off by default. OpenAI-compatible clients can use the address and separate API key shown there. [Local AI external API](TECHNICAL.md#本地-ai-對外-api)
