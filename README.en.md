![AgenticOS logo](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/en/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS is a Linux operating system with an AI assistant on its home screen. Tap the microphone to ask a question, or switch to the desktop to continue a conversation, inspect the system or build an app with a keyboard and mouse. The x64 and ARM64 editions share a native desktop and Rust services.

**[Download the installation ISOs](https://github.com/VaderChen/AgenticOS/releases/latest)** · [Quick installation](#quick-installation) · [Online updates](#online-updates) · [Desktop and apps](#desktop-and-apps) · [Technical manual (繁體中文)](TECHNICAL.md)

## Choose installation media

| Device | Installation media | Size |
| --- | --- | ---: |
| Intel or AMD x64 UEFI PC, or x64 virtual machine | [x64 standard ISO](https://backup.mars-cloud.com/apps/agenticos/releases/0.26.1203-build.1507/installer/X64/standard/AgenticOS-X64-standard.iso) | 358.3 MiB |
| ARM64 UEFI virtual machine | [ARM64 standard ISO](https://backup.mars-cloud.com/apps/agenticos/releases/0.26.1203-build.1507/installer/ARM64/standard/AgenticOS-ARM64-standard.iso) | 381.4 MiB |
| Lenovo Tab P10 (root required, for reference only) | [Tablet installation, USB recovery and OTA](ota/README.md) | Varies by board package |

The standard ISOs are **0.26.1203 build 1507**. Both ISOs have been boot-tested in UEFI virtual machines of the corresponding architecture through the developer tools step in the installer. The P10 boots from internal eMMC with a board-specific kernel and boot image. [Installation media release](https://github.com/VaderChen/AgenticOS/releases/tag/v0.26.1203-build.1507)

## Online updates

Open Software update from the top-left system menu to check for **0.26.1204 build 0444**. The Vulkan compositor can submit multiple small regions together, and Chrome and native app windows skip background painting wherever content already covers it. Chrome decodes scrolling frames faster, and both Chrome and WebView release their decoding buffers when idle. Background plans save intermediate results and can cancel active model requests and host queries. Use `agenticos-monitor cpu-cgroup --json` to inspect CPU quotas and throttling. System tools include `taskset`, `chrt`, `ionice`, and `renice`. [Signed version index](https://backup.mars-cloud.com/apps/agenticos/versions.json)

The desktop and Rust services show agent tool progress, restore context in long conversations, offer local AI setup on first boot, and show a waiting dialog during shutdown or restart.

The x64 and ARM64 OTA kernel is Linux **6.18.66 LTS**. Chrome and WebView can run natively on systems that meet the sandbox requirements. The P10 currently uses its board-specific kernel and compatibility mode. [Browser tests and performance across all three platforms](TECHNICAL.md#webview-與-chrome-三平台實測)

## Quick installation

Connect to a network and prepare a **blank disk of at least 12 GiB**. For a virtual machine, attach the matching ISO as an optical disc and create a separate blank virtual disk.

1. Boot the installer in UEFI mode. Under Local administrator, choose the username and password for unlocking the desktop and signing in over SSH.
2. After saving the account, choose OpenAI, Claude or a custom Responses API. Enter the API key, then select a default model. To skip this step, choose Set up later. You can return to System settings → Connectivity → AI provider.
3. Choose whether to install GCC, G++, Rust and Cargo. Check the target disk before confirming the write. You can also install these tools later from System settings → System → Developer tools.
4. Remove the installation media and reboot from the system disk. For future updates, open Software update in the top-left system menu, review the changes and confirm to see download and installation progress.

## Desktop and apps

| Task | Where to start |
| --- | --- |
| Ask a question by voice | In conversation mode, tap the microphone at the bottom right. It is off at startup. Temporary conversations are kept for 30 minutes and do not appear in desktop conversation history. |
| Resume your work | Choose Desktop mode in the top-left system menu to open conversation history, read Markdown and mathematical formulas, or open another window. |
| Check the device | Select the network icon for Wi-Fi and Ethernet details. Open Activity monitor in the system menu to inspect CPU, memory and I/O activity by PID. |
| Build an app | Ask the desktop assistant to make a to-do list app, then open or uninstall it from Apps. You can also import an existing `.aosapp`. [Calculator](apps/calculator.aosapp) · [3D viewer](apps/solid.aosapp) |

## System architecture

Linux manages hardware and processes. The native C desktop handles windows, touch and graphics. Rust services manage conversations, AI providers, apps and system tools. Apps can use native controls, WebView or a Vulkan view. The updater selects signed APK packages for the desktop and tools according to the architecture and board. [Architecture, build and verification](TECHNICAL.md) · [Signed version index](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [Third-party notices](assets/NOTICE.txt)
