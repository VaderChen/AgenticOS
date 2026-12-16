# Desktop and apps

## Desktop agents, Terminal and Office · 0.26.1216 build 1741

Switch between account, API key and local providers. Office can install conversion tools through Terminal. Open SVGs in the image viewer and PDFs in the standalone reader. A trip cost calculator is included.

In Terminal, ordinary `sudo` commands from the shared `agenticos` account now target root by default. Existing password checks and authorization rules still apply. Verify with `sudo id -u` and expect `0`.

## Agent chat and image editing · 0.26.1215 build 1740

Choose an installed model, adjust reasoning effort and paste attachments in desktop chat. Rename or delete conversations from the sidebar menu.

Choose a size in image mode. When editing a picture, use the switches beside Send to preserve the face or pose. New images keep the model and size without inheriting the previous seed or face region.

## YourDesk remote control and spreadsheet forecasts · 0.26.1215 build 1202

YourDesk supports persistent sharing with a preset password. When connecting from a Mac, ⌘C maps to Ctrl+C by default. Streaming prefers HEVC, then H.264 and JPEG, depending on both devices.

[YourDesk open-source project on GitHub](https://github.com/VaderChen/YourDesk)

[Download YourDesk](https://github.com/VaderChen/YourDesk/releases/latest) for Windows (x64 or ARM64, unzip and run) or macOS (Apple silicon, install from the DMG) to connect with AgenticOS. Set a preset password and enable persistent sharing on the device you want to control. Enter its device ID and password on the other device.

Forecast missing values with a linear trend in Sheets or present a range of slides. New apps cover timesheets, bill splitting and working days. Choose a freshwater or marine aquarium as a screen saver. Track Agent plans with `agenticos --plan-status --watch` and find tools by app through local MCP.

## Local models and web chat · 0.26.1214 build 1729

AI provider now separates local chat and image models. Choose one of seven aspect ratios at standard or high resolution. On x64 devices with the web chat service installed, the Local section has separate HTTP and HTTPS switches with startup and runtime status. Prefer HTTPS because HTTP is unencrypted.

Activity Monitor compares active and inactive memory. Agent plans support strict limits, and local MCP clients can check web chat with `chat_web_status`. JSON Tools can reverse records. Table Tools can change case and normalize whitespace.

## Background desktops, calendar and reconciliation · 0.26.1214 build 1057

Press Super + Tab to manage up to eight desktops. In Quick Search, select apps with F6 and press Shift + Enter to launch them on a new background desktop or move a group of open windows there.

Calendar finds free time and Table Tools flags unmatched rows in both tables. Local MCP exposes these actions and background window management to agents. Linux adjusts parallel work in response to CPU throttling.

## Desktop tools and local MCP · 0.26.1213 build 0958

New apps count text, convert timestamps and convert units. Table Tools can filter, group and sum CSV data. JSON Tools can sort keys and convert JSONL. The development tools now include SVN, diff and patch.

Run `agenticos --local-tool --list` to see available tools. Start `agenticos --mcp` to give trusted agents access to CLI tools and the tools exposed by the unlocked desktop and kernel.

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
