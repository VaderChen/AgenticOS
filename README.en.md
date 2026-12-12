![AgenticOS logo](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/en/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

Original AgenticOS code is available under the [MIT License](LICENSE). [Third-party components](assets/NOTICE.txt) retain their own licenses.

AgenticOS is a Linux operating system with an AI assistant on its home screen. Tap the microphone to ask a question, or switch to the desktop to continue a conversation, inspect the system or build an app with a keyboard and mouse. The x64 and ARM64 editions share a native desktop and Rust services.

**[Download the installation ISOs](#choose-installation-media)** · [Quick installation](#quick-installation) · [Online updates](#online-updates) · [Desktop and apps](#desktop-and-apps) · [Apple app](#apple-app) · [Technical manual (繁體中文)](TECHNICAL.md)

## Choose installation media

| Device | Installation method | Size |
| --- | --- | ---: |
| Intel or AMD x64 UEFI PC, or x64 virtual machine | [x64 standard ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1212-build.0612/AgenticOS-X64-standard.iso) | 781.3 MiB |
| ARM64 UEFI virtual machine | [ARM64 standard ISO](https://github.com/VaderChen/AgenticOS/releases/download/v0.26.1212-build.0612/AgenticOS-ARM64-standard.iso) | 788.4 MiB |
| Lenovo Tab P10 (root required, for reference only) | [Tablet installation, USB recovery and OTA](ota/README.md) | Varies by board package |
| Apple silicon Mac (macOS 14 or later) | [Apple app prototype (build with Xcode)](#apple-app) | Varies by build |
| iPad (iPadOS 17 or later) | [Apple app prototype (sign and install with Xcode)](#apple-app) | Varies by build |

Both ISOs were tested in matching UEFI virtual machines through the graphical installer. The P10 boots from internal eMMC with a board-specific kernel and boot image.

## Online updates

Open Software update from the top-left system menu to check for updates. The signed index lists the five most recent OTA versions, with installation media and packages for each version. [Signed version index](https://backup.mars-cloud.com/apps/agenticos/versions.json)

**0.26.1212 build 2113 · OTA**

Agentic Office can export a page range to PDF. Compare cities at a specific time in World Clock, export stopwatch laps as CSV, and restart countdowns.

Filter processes by state in Activity Monitor. In Git diffs, adjust context lines, jump between changes across pages, and copy multiple lines. The CLI and local agents can also query process states and diff statistics.

Install through Software Update and restart. This OTA supports ARM64 and x86‑64. The standard ISO remains at build 0612.

**0.26.1212 build 1729 · Agentic Office**

Open Word documents (DOCX), Excel workbooks (XLSX) and PowerPoint presentations (PPTX) in **Applications → Productivity → Agentic Office**. Save in the original format or choose **File → Export PDF**. Export includes unsaved edits and preserves the source and undo history. Choose a new filename for each PDF.

Documents and slides support 16 highlight colors. Workbooks support formulas, named ranges and multiple sheets. Complex layouts or missing fonts can change how a PDF looks compared with Microsoft Office.

This is a Linux desktop OTA update. The installation ISOs remain at build 0612. After installation, run Software Update and restart. If the document engine or Calc is missing, connect to the internet and run the following command in Terminal.

```sh
sudo apk --repository https://dl-cdn.alpinelinux.org/alpine/v3.24/community add libreoffice-writer libreoffice-impress libreoffice-calc python3 poppler-utils
```

**0.26.1211 build 1846** · The Linux desktop samples MP4 frames directly in Vulkan for wallpaper previews and blur. RTX decoding defaults to low power, with auto boost available in Wallpaper settings.

**0.26.1211 build 1807** · The desktop remembers each app’s window position, size and tile placement. The volume slider has a mute button. Notification Center groups alerts by time and supports unread filtering, clearing and Do Not Disturb. Activity Monitor shows live memory usage, allocation and swap.

The desktop and Rust services show agent tool progress, restore context in long conversations, offer local AI setup on first boot, and show a waiting dialog during shutdown or restart.

x64 and ARM64 use a Linux LTS kernel. Chrome and WebView can run natively on systems that meet the sandbox requirements. Websites reflow when you resize the Chrome window. The P10 currently uses its board-specific kernel and compatibility mode. [Browser tests and performance across all three platforms](TECHNICAL.md#webview-與-chrome-三平台實測)

Once a local model is running, you can enable LAN access under Local AI → External API. Access is off by default. OpenAI-compatible clients can use the address and separate API key shown there. [Local AI external API](TECHNICAL.md#本地-ai-對外-api)

## Quick installation

Prepare **at least 12 GiB of installation space**. The ISO installs the base system offline. Additional packages install after startup when a network is available. For a virtual machine, attach the matching ISO as an optical disc and create a separate blank virtual disk.

1. Boot the installer in UEFI mode. Under Local administrator, choose the username and password for unlocking the desktop and signing in over SSH.
2. After saving the account, choose OpenAI, Claude or a custom Responses API. Enter the API key, then select a default model. To skip this step, choose Set up later. You can return to System settings → Connectivity → AI provider.
3. Choose whether to install GCC, G++, Rust and Cargo. If you choose to erase a disk, check the target in the confirmation dialog and select Install now. You can also install developer tools later from System settings → System → Developer tools.
4. Remove the installation media when setup finishes. The wizard restarts the system automatically by default. On first boot, the desktop opens Wi-Fi setup if there is no network connection.

To run the Agent locally, skip online provider setup during installation and choose a model from the Local AI dialog on first boot. You can also open System settings → Connectivity → AI provider → Local AI. Choose from Qwen3, Qwen4-35B-A3B and Inkling 2 Mini. Inkling needs about 16.4 GiB of storage for its weights and has a recommended 24 GiB of RAM. The setup dialog shows download and verification progress and activates the model once it is ready. [Model setup and test results](TECHNICAL.md#linux-安裝媒體與套件來源)

## Desktop and apps

| Task | Where to start |
| --- | --- |
| Use the traditional desktop | Choose Traditional desktop from the top-left system menu. Open tools from the desktop icons or Dock. Right-click an empty area and choose Change Wallpaper. |
| Resize icons | In Dock settings, set Icon size to 16–64 px. Desktop shortcuts resize with the Dock. Each label stays centered beneath its icon, with a background that fits the icon size and text width. |
| Ask a question by voice | In conversation mode, tap the microphone in the lower-right corner. Light ribbon is the default appearance. Use the gear to change it. The microphone is off at startup. Temporary conversations are kept for 30 minutes. Assistant mode history lists saved conversations. |
| Resume a conversation | Choose Assistant mode in the top-left system menu to open conversation history, read Markdown and mathematical formulas, or open another window. The window title identifies the assistant, and the connection status appears above the conversation. |
| Check the device | Select the network icon for Wi-Fi and Ethernet details. Open Activity monitor in the system menu to inspect CPU, memory and I/O activity by PID. |
| Copy or paste text | Right-click a system text field or use Ctrl+C and Ctrl+V. Toggle the on-screen keyboard from the status bar. In Clipboard History, pin frequently used text or clear unpinned entries. In VirtualBox, enable Shared Clipboard in the Devices menu. |
| Find files or inspect Git changes | In the file list, press F3 to jump by filename prefix or F8 to select multiple items with checkboxes. Open Git Status → Commit History and select a commit to see the files it changed. |
| Search text within selected file types | Press Ctrl+Shift+F in Files and enter text with optional criteria such as `ext:log depth:2`. Preview the matching line, save the search, or run it in the terminal with `--files search-content`. |
| Verify downloads | In Files, open Get Info for `SHA256SUMS` or a `.sha256` file and choose Verify SHA-256 Manifest. In the terminal, run `agenticos --files verify-sha256 SHA256SUMS`. |
| Adjust physical keyboard input | Open System Settings → Language & Input to configure Slow Keys, Bounce Keys, and Sticky Keys. |
| Search shared agent memory | Open System Settings → System → Global Memory and select the search icon to search keys or contents. |
| Enter credentials for the agent | The agent can prefill the entry name and connection details, then open Credential Vault so you can enter the password or key locally. |
| Build an app | Ask the desktop assistant to make a to-do list app, then open or uninstall it from Apps. You can also import an existing `.aosapp`. [Calculator](apps/calculator.aosapp) · [3D viewer](apps/solid.aosapp) |

## Apple App

The AgenticOS Apple app is a development prototype for Apple silicon Macs running macOS 14 or later and iPads running iPadOS 17 or later. Install and launch separate ARM64 Linux desktop environments inside the app, then use a keyboard and mouse, touch, or voice. The app can connect to an OpenAI-compatible Responses API or run GGUF models locally with llama.cpp. [Build instructions, iPad setup and supported features](apple-app/README.en.md)

## System architecture

Linux manages hardware and processes. The native C desktop handles windows, touch and graphics. Rust services manage conversations, AI providers, apps and system tools. Apps can use native controls, WebView or a Vulkan view. The updater selects signed APK packages for the desktop and tools according to the architecture and board. [Architecture, build and verification](TECHNICAL.md) · [Signed version index](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [Third-party notices](assets/NOTICE.txt)
