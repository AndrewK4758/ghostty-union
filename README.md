# Ghostty Union

A native Qt6 Widgets cross-platform terminal emulator (**Linux**, **WSL2**, **macOS**, and **Windows PowerShell/ConPTY**) powered by **`libghostty-vt` (1.0+)**, featuring a **Solar Forge** cockpit UI and default terminal palette (with built-in **Ollie** theme switching), dynamic nested split trees with drag-and-drop rearrangement, native session & layout persistence, and a mounted **74px live system telemetry bar**.

> **Looking for WSL2, macOS & Windows Testers!**
> With the `v1.0.0` release, native **macOS** (POSIX PTY + Mach/BSD telemetry) and **Windows** (ConPTY + PowerShell 7/5.1 + Win32 telemetry) backends are now included alongside Linux/WSL2. We are actively looking for community testers on **WSL2 / WSLg**, **macOS** (Apple Silicon & Intel), and **Windows 10/11 (PowerShell)** to verify builds, HiDPI rendering, and platform edge cases. Please open an issue or PR with your OS version, Qt6 version, and any build or runtime logs!

## Features

### Terminal Engine (`libghostty-vt 1.0+`)
- **Full VT & protocol support:** Truecolor (24-bit RGB), built-in **Solar Forge** (default) and Ghostty **Ollie** palettes (switchable live via right-click **Terminal Theme** menu, persisted in settings, or overridden via `--theme solar-forge|ollie`), Kitty Keyboard Protocol & `modifyOtherKeys`, SGR mouse tracking, focus events, bracketed paste, synchronized output holds (mode `2026`), and double/dotted/dashed/curly underlines.
- **Inline graphics & Solar Forge image inspector (Kitty Graphics + iTerm2 `OSC 1337`):**
  - Full **Kitty Graphics Protocol** rendering (`320 MB` storage budget, direct `t=d`, local file `t=f`, temp file `t=t`, POSIX shared memory `t=s`, `a=f`/`a=a` animations, fixed/relative placements, and `U+10EEEE` virtual Unicode placeholders for TUI avatars/diagrams) plus **iTerm2 `OSC 1337 ; File=inline=1`** support across all Qt6 image formats (PNG, WebP, JPEG, AVIF, JPEG-XL, SVG, GIF, QOI).
  - **5-layer z-ordered compositing & native HiDPI:** Reports physical device-pixel cell dimensions (`TIOCSWINSZ` / `XTWINOPS`) for crisp 1:1 HiDPI rasterization, composites `BELOW_BACKGROUND` / cell BGs / `BELOW_TEXT` / foreground text / `ABOVE_TEXT` layers accurately, and strips `U+10EEEE` placeholder diacritics when copying plain-text selections.
  - **Interactive image UX:** Right-click any inline image for **Inspect Image…**, **Copy Image**, or **Save Image As…**, or `Ctrl+Hover` / `Ctrl+Click` to open the zoomable, pannable **Solar Forge Image Inspector** lightbox.
- **High-throughput rendering:** Per-row `QPixmap` cache keyed by `libghostty-vt` dirty state and selection range, 50,000-line / 50 MiB scrollback buffer, HiDPI-snapped font metrics (`FiraCode Nerd Font SemBd` with monospace fallback), and an animated interactive scrollbar gutter.
- **Shell integration & link handling:**
  - Auto-detects `xterm-ghostty` terminfo (`/usr/share/terminfo/x/xterm-ghostty`, falling back to `xterm-256color`), packaged Ghostty Zsh resources (`/usr/share/ghostty` on Linux and `/Applications/Ghostty.app/Contents/Resources/ghostty` on macOS) with single-`OSC 133;C;cmdline_url` coordination, and cross-OS PowerShell (`pwsh` / `powershell.exe`) OSC 133 hooks via inline UTF-16LE Base64 `-EncodedCommand` (zero `.ps1` disk scripts, compatible with Windows `ExecutionPolicy = Restricted`).
  - `OSC 7` / PWD tracking for inheriting working directories in new tabs and splits.
  - `OSC 8` hyperlinks plus plain-text URL and `file:line:col` detection on `Ctrl+Hover` / `Ctrl+Click` (opens `file:line:col` in `kate` if present, otherwise `xdg-open` via `QDesktopServices`).
  - `OSC 52` clipboard writes and `OSC 9` / `OSC 777` desktop notifications via `org.freedesktop.Notifications`.
- **Leaked TUI mode recovery:**
  - Automatically sanitizes leaked input/display modes (Kitty keyboard stack, `modifyOtherKeys`, alternate screen, mouse tracking, focus reporting, synchronized output hold, hidden cursor) immediately after `OSC 133;D` (`GHOSTTY_SEMANTIC_PROMPT_COMMAND_END`) reaches VT ground — recovering cleanly from abruptly killed remote SSH TUIs without disturbing prompt modes or Powerlevel10k `OSC 133;A` redraws.
  - Non-destructive manual soft reset (`Ctrl+Shift+K` or right-click **Reset Input Modes**) cancels unfinished escape sequences and restores normal input without clearing scrollback.

### Mounted System Telemetry Bar (`74px`)
- **Live oscilloscope cards:** CPU load + max package temperature, RAM used (GiB & %), dynamically enumerated 1-to-N GPU cards (load, temperature, power, plus NVIDIA hotplug detection via `/proc/driver/nvidia/gpus`), network throughput + private/public IPv4 (click top row to copy private IP, bottom row to copy public IP), interactive WireGuard VPN tunnel card with per-tunnel `↓`/`↑` traffic indicators (click to open the multi-tunnel VPN menu), and a 1-second chronometer.
- **Power-aware & resilient:** Automatically unsubscribes from `org.kde.ksystemstats1` sensor updates whenever the window is minimized or hidden, and automatically reconnects, rediscovers GPUs, and re-subscribes across `org.kde.ksystemstats1` / `plasma-ksystemstats.service` restarts (with a 2-second disconnect grace period before clearing stale readouts or triggering D-Bus reactivation).

### Tabs & Dynamic Splits
- Nested horizontal and vertical split trees per tab with directional focus navigation, resizing, split zoom, orientation rotation, equalization, and MRU focus restoration when panes close.
- Live drag-and-drop pane rearrangement: swap panes, dock to any edge or root edge, or detach a split into its own tab.
- Custom Solar Forge modals for tab renaming, tab close confirmation, and window session save prompts, plus adaptive tab bar sizing.
- **Native session & layout persistence:** Save tabs, custom tab titles, nested split trees (orientations & ratios), pane working directories (`OSC 7` + Linux `/proc/<pid>/cwd`), per-pane command history IDs, and window geometry to `~/.config/ghostty-union/session.json`. Prompts on manual window close (with single-window **Save & Close** or multi-window **Save All (N)** array support), or save anytime via `Ctrl+Shift+S` / tab bar context menu. Restores automatically on launch unless `-d`, `--no-restore`, `--profile`, or `--shell` is passed.
- **Per-tab & per-pane shell profiles (Windows, Linux, macOS):** Auto-discovers installed shells—including **PowerShell 7**, **Windows PowerShell**, **Command Prompt**, **Git Bash**, and registered **WSL2 distributions** on Windows, plus **Zsh**, **Bash**, **Fish**, **PowerShell (`pwsh`)**, **Nushell**, and **sh** on Linux/macOS—and merges optional custom profiles from `~/.config/ghostty-union/profiles.json`. Use the tab bar `+` / `▾` split-button to launch tabs in any shell, **Switch Current Pane Shell**, or choose **Set Default Profile**; right-click any pane for **Switch Pane Shell** / **Split Right With Shell** / **Split Down With Shell** (or tabs for **New Tab With Shell** / **Switch Active Pane Shell** / **Duplicate Tab**); and plain-split panes to inherit the active pane's shell. Mixed-shell layouts persist and restore across restarts in `session.json`.
- **Per-pane isolated shell history (Linux, macOS, Windows):** Each terminal split/tab starts with its own isolated history file under `<config>/pane-history/<paneId>.history` (`Zsh`, `Bash`, and `PowerShell`/`pwsh` `PSReadLine`), keeping Up-Arrow isolated per pane, persisting saved session panes across restarts, skipping unused history files for non-wrapped shells (`cmd.exe`, `wsl.exe`, `/bin/sh`), and automatically cleaning up unsaved/closed pane histories without disturbing concurrent windows.
- **Workspace Setup presets & Easy Commands:** Click the tab-bar **Workspace Setup** button to capture, create, edit, delete, or launch named multi-tab/multi-pane layouts (with per-pane shell profiles, working directories, and labels) stored atomically (`0600`) in `workspaces.json` (override via `GHOSTTY_UNION_WORKSPACES_PATH`; opt out of managed Zsh/Bash/PowerShell OSC 133 hooks across Linux, macOS, and Windows via `GHOSTTY_UNION_NO_OSC133=1`). Manage Global, Preset, or Pane-scoped **Common Commands**, insert saved commands without pressing Enter via the per-pane Easy Commands menu (with a top **Save Last Command** shortcut when the latest command is unsaved), bookmark executed OSC 133 command rows on hover (including collapsed transient prompts), right-click any valid single-line selection or tracked command row to **Save Selection / Command to Common Commands** (working across `cmd.exe`, Git Bash, WSL2, `ssh`, Bash 3.2, and `tmux` while leaving idle menus unchanged), and save or dismiss non-blocking 3x repeat suggestions (excluding echo-off prompts, alt-screen TUIs, leading-space commands, and inline secrets).
- **Compact nested context menus & dockable Help guide:** Terminal right-click menus keep **Copy**, **Paste**, **Split Right**, **Split Down** top-level with **Pane & Splits**, **Terminal**, **Config**, and **Help** submenus; tab-bar menus keep core tab actions top-level with **Shell**, **Layout & Session**, **Config**, and **Help** submenus. Open **Help → Config & Keymap Guide…** (or **Dock Guide as Side Pane**) for a themed **Quick Guide**, searchable 50-action **Key Map**, and 12-section **TOML Reference** with 1-click snippet copying.

### Desktop-to-Mobile Session Handoff
- **Opt-in persistent daemon & blind E2EE relay:** Enable `[session].daemon_enabled = true` and configure `[mobile]` to attach panes to `ghostty-uniond` and relay opaque end-to-end encrypted (`Noise_XX` pairing, `Noise_IK` reconnect) traffic through the zero-knowledge relay (`relay/`). When paired and configured, `ghostty-uniond` automatically enters authenticated standby on startup (zero terminal bytes streamed until a confirmed `Noise_IK` handshake wakes it; opt out with `--no-auto-standby`), uses 30s/15s WebSocket Ping/Pong keepalive with sleep/wake clock-jump detection to reconnect immediately after suspend/resume, and supports native login autostart via `--install-autostart` / `--uninstall-autostart` / `--autostart-status` (`systemd --user` on Linux, `LaunchAgent` on macOS, `HKCU\...\Run` on Windows) or the tray **Start Daemon at Login** toggle. Re-pairing automatically deduplicates matching device names or static keys and revokes superseded room slots. Optionally bind `--direct-listen` / `[mobile].direct_listen` (`host:port`) and advertise `[mobile].direct_advertise` for a direct LAN/WireGuard `Noise_IK` TCP fast-path with automatic relay failover.
- **One-click desktop workspace transfer:** Use the top-right setup menu's **Send Workspace to Mobile** (automatically spawns pending daemon tabs so the entire desktop workspace appears on mobile) and **Pull Back All from Mobile** (reclaims all leased panes and stops handoff), or send/pull individual panes from the tab context menu.
- **Android companion app:** Independent open-source companion app (`io.github.andrewk4758.ghosttyunion`) powered by `libghostty-vt` over JNI with bundled `FiraCode Nerd Font Mono`, a multi-host switcher sheet with per-host direct LAN/WireGuard endpoint editing and `Direct`/`Relay` status, an inline buffered prompt box (with Gboard autocomplete, swipe, voice-to-text, a pinned **Prompt / Raw** toggle, inline history suggestion chips, and a searchable local **Command History** sheet with Load/Run/Pin/Delete and secret filtering), a switchable `Keys` / `Arrows` accessory-bar menu (giving full width to either `Esc`/`Tab`/`Ctrl`/`Alt`/`Paste` or hold-to-repeat `← ↑ ↓ →` arrows with DECCKM SS3 cursor support), long-press touch text selection with Copy/Line/All/Clear and zoom reset pill, a customizable quick-key strip with sticky **Ctrl**/**Alt** and saved snippets, guarded remote tab creation / pane splitting / exited-pane cleanup (`PaneManage`), automatic Wi-Fi/mobile-data reconnect, a mirrored desktop tab-to-pane bottom sheet displaying running foreground program names, always-bottom-pegged resizing, and a Mobile Settings **Allow screenshots** toggle (fail-closed `FLAG_SECURE` default).
- **iOS companion app:** SwiftUI iOS 17+ companion client (`mobile/ios/`) reusing `libs/proto` and `libghostty-vt` via a statically linked pure-C ABI XCFramework (`mobile/ios/Bridge/`), Keychain-backed multi-host storage with direct LAN/WireGuard TCP failover, DECCKM-aware switchable `Keys` / `Arrows` accessory-bar menu, local command history, and XcodeGen project (`project.yml`).
  - **Download & install from GitHub Releases:** Download `ghostty-union-<version>-ios-unsigned.ipa` (and `.sha256` checksum) from the [latest GitHub Release](https://github.com/AndrewK4758/ghostty-union/releases/latest), verify the checksum with `sha256sum -c` (or `shasum -a 256 -c`), and sideload onto iOS 17+ using AltStore, SideStore, Sideloadly, TrollStore, or Xcode re-signing. *(No Apple Developer certificate is embedded; TestFlight / App Store distribution requires signing with an Apple Developer team.)*
  - **Android download & install from GitHub Releases:** Download `ghostty-union-<version>-android.apk` (and optional `.sha256` checksum) from the [latest GitHub Release](https://github.com/AndrewK4758/ghostty-union/releases/latest), verify the checksum with `sha256sum -c`, allow **Install unknown apps** for your browser/file manager on Android, and tap the APK to install. *(Note: release-signed APKs are published once the repository release signing key is configured; switching from a local debug build requires a one-time uninstall and QR re-pair.)*
- See [`docs/mobile-handoff.md`](docs/mobile-handoff.md) for architecture, configuration, self-hosting, Android builds, and security details, [`docs/play-store-release.md`](docs/play-store-release.md) for Google Play release builds, and [`PRIVACY.md`](PRIVACY.md) for the Android privacy policy.

---

## Keyboard Shortcuts

Shortcuts are fully customizable in `config.toml` and automatically select a conflict-free OS/DE preset (`auto` detects Ubuntu/Fedora GNOME, KDE Plasma, tiling WMs/WSLg, Windows 10/11, and macOS). Context menus and tooltips dynamically reflect your active bindings.

### Window, Config & Tabs
| `default` / `kde` (Linux / WSLg) | `macos` | Action |
|---|---|---|
| `Ctrl+Shift+N` | `Cmd+N` | New window (inherits active working directory) |
| `Ctrl+Shift+S` | `Cmd+S` | Save current window(s), tabs, splits, and working directories to session layout |
| `Ctrl+,` | `Cmd+,` | Open `config.toml` (creates commented starter file if absent) |
| `Ctrl+Shift+,` | `Cmd+Shift+,` | Reload `config.toml` live across all open windows |
| `Ctrl+Shift+B` | `Cmd+Shift+B` | Toggle telemetry bar visibility |
| `Ctrl+Shift+T` | `Cmd+T` | New tab |
| `Ctrl+Shift+A` | `Cmd+Shift+A` | Rename current tab |
| `Ctrl+Shift+W` | `Cmd+W` | Close active split (or prompt to close tab if last split) |
| `Ctrl+Tab` / `Ctrl+PageDown` | `Ctrl+Tab` / `Cmd+Shift+]` | Next tab |
| `Ctrl+Shift+Tab` / `Ctrl+PageUp` | `Ctrl+Shift+Tab` / `Cmd+Shift+[` | Previous tab |
| `Alt+1` .. `Alt+8` | `Cmd+1` .. `Cmd+8` | Switch to tab 1..8 |
| `Alt+9` | `Cmd+9` | Switch to last tab |

### Splits (Conflict-Free Across OS/DE Presets)
| Action | `default` / `kde` | `gnome` (Ubuntu/Fedora) | `windows` (Win 10/11) | `macos` |
|---|---|---|---|---|
| Split right | `Ctrl+Shift+}` / `Ctrl+Shift+O` | `Ctrl+Shift+}` / `Ctrl+Shift+O` | `Ctrl+Shift+}` / `Ctrl+Shift+O` | `Cmd+D` |
| Split down | `Ctrl+Shift+{` / `Ctrl+Shift+E` | `Ctrl+Shift+{` | `Ctrl+Shift+{` / `Ctrl+Shift+E` | `Cmd+Shift+D` |
| Focus neighbor split | `Ctrl+Alt+Arrow` | `Alt+Arrow` | `Alt+Arrow` | `Cmd+Alt+Arrow` |
| Resize active split | `Alt+Shift+Arrow` | `Alt+Shift+Arrow` | `Ctrl+Shift+Arrow` | `Cmd+Ctrl+Arrow` |
| Move / swap split | `Ctrl+Alt+Shift+Arrow` | `Ctrl+Alt+Shift+H/J/K/L` | `Ctrl+Alt+Shift+Arrow` | `Cmd+Alt+Shift+Arrow` |
| Rotate split orientation | `Ctrl+Shift+R` | `Ctrl+Shift+R` | `Ctrl+Shift+R` | `Cmd+Shift+R` |
| Equalize split sizes | `Ctrl+Alt+Shift+E` | `Ctrl+Alt+Shift+E` | `Ctrl+Alt+Shift+E` | `Cmd+Alt+Shift+E` |
| Toggle split zoom | `Ctrl+Shift+Return` | `Ctrl+Shift+Return` | `Ctrl+Shift+Return` | `Cmd+Shift+Return` |

### Terminal
| `default` / `kde` / `gnome` | `windows` | `macos` | Action |
|---|---|---|---|
| `Ctrl+Shift+C` / `Ctrl+Shift+V` | `Ctrl+Shift+C` / `Ctrl+Shift+V` | `Cmd+C` / `Cmd+V` | Copy selection / Paste clipboard |
| `Ctrl+Click` | `Ctrl+Click` | `Cmd+Click` | Open hyperlink/`file:line:col`, or Solar Forge Image Inspector |
| `Ctrl+Shift+K` | `Ctrl+Shift+K` | `Cmd+Shift+K` | Soft reset terminal input & display modes (keeps scrollback) |
| `Ctrl+Shift+Up` / `Down` | `Ctrl+Shift+PageUp` / `PageDown` | `Cmd+Up` / `Cmd+Down` | Jump to previous / next semantic prompt (`OSC 133`) |
| `Shift+PageUp` / `PageDown` | `Shift+PageUp` / `PageDown` | `Shift+PageUp` / `PageDown` | Scroll half-page up / down |
| `Ctrl++` / `Ctrl+=` / `Ctrl+Shift++` | `Ctrl++` / `Ctrl+=` / `Ctrl+Shift++` | `Cmd++` / `Cmd+=` / `Cmd+Shift++` | Zoom font in |
| `Ctrl+-` | `Ctrl+-` | `Cmd+-` | Zoom font out |
| `Ctrl+0` | `Ctrl+0` | `Cmd+0` | Reset font size |
| `Ctrl+Backspace` | `Ctrl+Backspace` | *(unbound)* | Erase previous word (`0x17`) |

> **macOS note:** Physical `Ctrl` keys (`Ctrl+C`, `Ctrl+D`, `Ctrl+Z`, etc.) always encode directly to the PTY as control sequences, while physical `Cmd` drives native application shortcuts and Cocoa modal text editing.

---

## Configuration (`config.toml`)

Ghostty Union supports an optional human-editable TOML configuration file. If absent, built-in defaults and saved UI preferences work seamlessly with zero files created on disk. Clicking **Open Config…** (or pressing `Ctrl+,` / `Cmd+,`) atomically creates a commented starter `config.toml` only when one does not already exist (never overwriting user dotfiles or symlinks).

### Config Locations & Precedence
- **Linux:** `~/.config/ghostty-union/ghostty-union/config.toml` (`$XDG_CONFIG_HOME/ghostty-union/ghostty-union/config.toml`)
- **macOS:** `~/Library/Preferences/ghostty-union/ghostty-union/config.toml`
- **Windows:** `%LOCALAPPDATA%\ghostty-union\ghostty-union\config.toml`
- **Path override:** `--config <path>` > `GHOSTTY_UNION_CONFIG_PATH` > default location above (resolved via Qt `AppConfigLocation`, alongside `session.json` and `profiles.json`)
- **Setting precedence (highest to lowest):** `CLI flags` > `GHOSTTY_UNION_* env vars` > `config.toml` > saved UI settings (`QSettings`) > `profiles.json` > built-in defaults

### Live Reload & Error Recovery
- Press `Ctrl+Shift+,` (`Cmd+Shift+,` on macOS) or choose **Config → Reload Config** from the tab/terminal context menu to reload changes live across every open window without terminating running shells or losing scrollback.
- Open **Help → Config & Keymap Guide…** from either context menu to inspect your live resolved `config.toml` path, active OS/DE keybind preset, searchable 50-action keymap, and copyable TOML section snippets (floating or docked beside the tab workspace).
- Enable opt-in automatic reload on save with `[config] auto_reload = true` (debounced at `200ms` with SHA-256 content-hash deduplication).
- Syntax errors or oversized (`> 1 MiB`) files fail safely: open windows retain their last-known-good configuration and display a non-blocking dismissible Solar Forge banner showing exact line/column diagnostics until fixed and reloaded.

### Sections Overview
- `[config]` — `auto_reload` (`false` by default)
- `[font]` — `family`, `size`, `zoom_step`, `zoom_min`, `zoom_max`, `cell_height_adjust`
- `[theme]` — `name` (`"solar-forge"`, `"ollie"`, or any standard Ghostty theme filename in `~/.config/ghostty-union/themes/` or `/usr/share/ghostty/themes/`)
- `[colors]` — `#RRGGBB` overrides for `background`, `foreground`, `cursor`, `cursor_text`, `selection_bg`, `selection_fg`, and 16-color `palette` array or `[colors.palette]` slots `"0"`..`"15"`
- `[terminal]` — `scrollback_max_bytes`, `scrollback_max_lines`, `cursor_style` (`block|bar|underline|block_hollow`), `cursor_blink`, `cursor_blink_interval_ms`, `bell` (`beep|none`), `clipboard_write` (`allow|deny`), `clipboard_read` (`deny|allow`, fail-closed by default), `clipboard_write_max_bytes`, `kitty_image_storage_limit_mb`, `kitty_image_mediums` (`["file", "temp", "shm"]`), `desktop_notifications`, `terminfo` (`"auto"` or explicit name), `confirm_unsafe_paste`, `unfocused_split_opacity`, `padding_x`, `padding_y`
- `[links]` — `editor`, `args`, `args_with_line`, `args_with_line_column` (direct argv launch with `{file}`, `{line}`, `{column}` — zero shell interpolation; falls back to built-in `kate` / system opener, and on Windows automatically falls back to `notepad.exe` when an extension such as `.toml` has no registered file association)
- `[window]` — `width`, `height` (fresh non-restored windows), `confirm_tab_close`, `confirm_window_close_session`, `tray_icon` (`true` by default), `close_to_tray` (`false` by default; ignored when no system tray is available), `tray_icon_style` (`"auto"`, `"color"`, or `"monochrome"`; auto uses monochrome template icon on macOS and color icon on Windows/Linux)
- `[session]` — `auto_restore`, `pane_history_retention_hours`, `daemon_enabled` (`false` by default; opt-in persistent daemon for mobile handoff)
- `[mobile]` — `relay_url` (`wss://` relay endpoint; `GHOSTTY_UNION_RELAY_URL` takes precedence), `idle_timeout_minutes` (`30` by default, `1..240`), `allow_remote_pane_manage` (`true` by default), `direct_listen` (optional LAN/WireGuard `Noise_IK` TCP bind `host:port`), `direct_advertise` (optional `host:port` embedded as `&direct=` in pairing URIs)
- `[telemetry]` — `visible`, `public_ip`, `public_ip_interval_sec`, `vpn_interface` (`GHOSTTY_UNION_VPN_INTERFACE` takes precedence)
- `[shells]` — `default_profile`, `profiles_path` (`GHOSTTY_UNION_PROFILES_PATH` takes precedence)
- `[updates]` — `check_on_startup`, `min_interval_hours` (`0` = every launch, or `1..720`)
- `[keybinds]` + layered platform overrides `[keybinds.linux]`, `[keybinds.gnome]`, `[keybinds.kde]`, `[keybinds.windows]`, `[keybinds.macos]` — supports `"preset"`, single chords, chord arrays, additive `"default"` sentinel (e.g. `new_tab = ["default", "Ctrl+Alt+T"]`), and `[]` / `"unbind"` to pass keys directly to terminal apps (`vim`, `tmux`, etc.)

### Optional Host OS Shortcut Reclaim Commands
Ghostty Union **never modifies host OS or desktop environment shortcut settings**. Its `gnome`, `windows`, and `macos` presets avoid known system hotkeys out of the box. If you prefer Linux `Ctrl+Alt+Arrows` split navigation under Ubuntu/Fedora GNOME, you can manually unbind GNOME workspace switching yourself:

```bash
# Optional user-run GNOME commands to reclaim Ctrl+Alt+Left/Right:
gsettings set org.gnome.desktop.wm.keybindings switch-to-workspace-left "[]"
gsettings set org.gnome.desktop.wm.keybindings switch-to-workspace-right "[]"
```

---

## Platform & Desktop Environment Support

**Short answer:** `ghostty-union` runs natively on **Linux** (any modern distro and X11/Wayland DE/WM, plus **WSL2/WSLg**), **macOS** (Apple Silicon & Intel), and **Windows 10/11** (native **ConPTY** with PowerShell 7 `pwsh.exe` / Windows PowerShell `powershell.exe` / `cmd.exe`). It is **not** locked to Arch Linux or KDE Plasma.

### What Is Required vs. Optional

| Component | Scope | Notes |
|---|---|---|
| **Terminal Backend (PTY)** | Built-in per OS | **Linux:** POSIX `<pty.h>` + `/proc/<pid>/cwd`. **macOS:** POSIX `<util.h>` + `libproc` (`proc_pidinfo`). **Windows 10/11:** Native **ConPTY** (`CreatePseudoConsole`) launching `pwsh.exe` → `powershell.exe` → `%COMSPEC%`. |
| **Qt 6.8+** (`Core`, `Gui`, `Widgets`, `Network`, `Test`, + `DBus` on Linux) | Required | Pure Qt6 Widgets app — no dependency on KWin, Plasma Shell, `KXmlGui`, or `KParts`. On older LTS Linux distros (e.g., Ubuntu 24.04 LTS / Debian 12 with Qt 6.4), `scripts/install.sh` automatically provisions Qt 6.8+ via `aqtinstall`. |
| **`libghostty-vt` >= 1.0** | Required | Packaged directly on Arch (`libghostty-vt`). On other Linux distros, macOS, and Windows, build from [`ghostty-org/ghostty`](https://github.com/ghostty-org/ghostty) via `zig build -Demit-lib-vt -Doptimize=ReleaseFast`. |
| **System Telemetry Bar** | Built-in per OS | **Linux:** Uses Qt6 `libksysguard` 6.0+ (`ksystemstats` over D-Bus) when available, and automatically falls back to a native Linux `/proc` & `/sys` backend (CPU, temperature, RAM, NET, NVIDIA `/proc` GPU tags) on distros without Qt6 `libksysguard` (such as Ubuntu 24.04 LTS / Debian 12). **macOS:** Native Mach/BSD (`host_statistics`, `sysctl`, `getifaddrs`) — no KDE dependencies. **Windows:** Native Win32 (`GetSystemTimes`, `GlobalMemoryStatusEx`, `GetIfTable2`) — no KDE dependencies. |
| **Ghostty terminfo & shell integration** | Optional | Auto-used if `/usr/share/terminfo/x/xterm-ghostty` and `/usr/share/ghostty` (Linux) or `/Applications/Ghostty.app/Contents/Resources/ghostty` (macOS) exist; otherwise cleanly falls back to `TERM=xterm-256color`. |
| **`kate`** | Optional | Used for `Ctrl+Click` on `file:line:col` links if found in `PATH`; otherwise falls back to `xdg-open` / system opener (`QDesktopServices`), with automatic `notepad.exe` fallback on Windows for unassociated files such as `.toml`. |
| **FiraCode Nerd Font** | Optional | Preferred font (`FiraCode Nerd Font SemBd`); falls back to the system monospace font if not installed. |

### Telemetry & Network Notes
- **System tray telemetry & WireGuard submenu:** Displays compact live CPU, RAM, LAN IP, and VPN status in both the tray tooltip and context menu, plus a one-click **WireGuard VPN** submenu for toggling tunnels and refreshing profiles directly from the tray. Staging installs into `/tmp/*` or `/var/tmp/*` automatically fall back to PATH-relative `ghostty-union` in `ghostty-union.desktop` (override with `GHOSTTY_UNION_DESKTOP_PREFIX` or `GHOSTTY_UNION_DESKTOP_EXEC`).
- **VPN telemetry card & multi-tunnel WireGuard menu:** Dynamically detects active WireGuard and VPN tunnels across **Linux** (`DEVTYPE=wireguard` in `/sys/class/net/*/uevent`, `tun_flags`, plus `wg*`/`tun*`/`tap*`/`tailscale*`/`zt*`/`nordlynx*`/`mullvad*`/`proton*` names — including custom names like `wg-andrew`, `home-lan`, or `btg`), **macOS** (`utun*`, `wg*`, `tun*`, `tailscale*`, `ipsec*`, `ppp*`), and **Windows** (`GetAdaptersAddresses` matching `"WireGuard Tunnel"`, `Wintun`, `OpenVPN`, `Tailscale`, etc., excluding Hyper-V/WSL/Teredo pseudo-adapters). Click the VPN card to open a stay-open Solar Forge menu listing available WireGuard profiles (`nmcli` on Linux, `scutil --nc list` plus filename-only `.conf` discovery on macOS, `sc.exe` services plus filename-only `Configurations` discovery on Windows), toggle any number of tunnels concurrently, copy individual tunnel IPs, and view independent per-tunnel `↓`/`↑` traffic indicators in both the menu and the adaptive `64px` card (`0`, `1`, `2-3`, and `4+` with `+N` overflow badge). Set `GHOSTTY_UNION_VPN_INTERFACE` to prioritize a specific interface when multiple tunnels are active.
- **Public IP lookup:** Periodically queries `api4.ipify.org` (with fallbacks to `ipv4.icanhazip.com` and `ifconfig.me/ip`) for the NET card's `PUB` readout.

---

## Quick Install (Automated Scripts)

> **Signed Packages (`pacman`, `apt`, `dnf`, Homebrew, `winget`):** See [docs/linux-packaging.md](docs/linux-packaging.md) and [docs/macos-windows-packaging.md](docs/macos-windows-packaging.md) for native package-manager instructions.

The automated install scripts check, download, and install all required dependencies (`CMake`, C++20 compiler, `Qt 6.8+`, optional Qt6 `libksysguard`/`libsensors` on Linux, the Zig version declared in `ghostty`'s `build.zig.zon`, and `libghostty-vt`), then build, run the test suite, and install `ghostty-union`.

### Linux (Arch, Fedora, Debian 12/13+, Ubuntu 24.04 LTS / 25.04+, openSUSE, WSL2) & macOS

Run directly without cloning first:
```bash
curl -fsSL https://raw.githubusercontent.com/AndrewK4758/ghostty-union/main/scripts/install.sh | bash
```

Or from a local checkout (supports `--prefix <dir>`, `--system` for `/usr/local`, `--qt-version <ver>`, `--qt-prefix <dir>`, `--ghostty-vt-prefix <dir>`, `--skip-deps`, `--run-tests`, `--skip-tests`, `--dry-run`, and `-y`/`--yes`; `ctest` is skipped by default during install):
```bash
./scripts/install.sh --dry-run   # Preview actions without modifying the system
./scripts/install.sh             # Install dependencies + ghostty-union into ~/.local
```

### Updating Existing Installations

Ghostty Union checks GitHub Releases on every launch (disable with `--no-update-check` or `GHOSTTY_UNION_NO_UPDATE_CHECK=1`) and displays a Solar Forge **Update Available** prompt whenever a newer stable release is published, allowing you to pull and install it directly or skip that version. You can also trigger **Check for Updates…** anytime from the terminal or tab bar right-click context menu.

You can also check or apply updates anytime from the command line:
- **Linux & macOS:** Run `ghostty-union-update` (installed into `<prefix>/bin/ghostty-union-update` from `scripts/update.sh`). Supports `--check-only`, `--yes`, `--ref <tag>`, `--prefix <dir>`, `--run-tests`, `--skip-tests`, `--dry-run`, and `--relaunch`.
- **Windows:** Run `& "$env:LOCALAPPDATA\Programs\ghostty-union\update.ps1"` (installed alongside `ghostty-union.exe` from `scripts/update.ps1`). Supports `-CheckOnly`, `-Yes`, `-Ref <tag>`, `-InstallDir <dir>`, `-RunTests`, `-SkipTests`, `-DryRun`, `-Relaunch`, and `-PauseOnError`. Clicking **Update Now** inside Ghostty Union opens a visible PowerShell updater console window, records output to `%APPDATA%\ghostty-union\update.log`, pauses on errors so failures remain readable, waits for running `ghostty-union.exe` windows to exit before replacing files, and relaunches Ghostty Union when finished.

### Windows 10/11 (PowerShell 5.1 & PowerShell 7+)

Run directly in PowerShell:
```powershell
irm https://raw.githubusercontent.com/AndrewK4758/ghostty-union/main/scripts/install.ps1 | iex
```

Or from a local checkout (supports `-InstallDir`, `-DepsDir`, `-QtVersion`, `-QtPrefix`, `-GhosttyVtPrefix`, `-RunTests`, `-SkipTests`, `-SkipShortcut`, `-NoPath`, and `-DryRun`; `ctest` is skipped by default during install):
```powershell
.\scripts\install.ps1 -DryRun    # Preview actions without modifying the system
.\scripts\install.ps1            # Install dependencies, deploy Qt DLLs, update PATH, and add Start Menu shortcut
```

> **Note:** On Windows, missing dependencies are installed automatically via `winget` (`Git.Git`, `Kitware.CMake`, `Microsoft.VisualStudio.2022.BuildTools` with C++20 tools, and `Python.Python.3.12` + `aqtinstall` for Qt 6.8+), followed by `windeployqt` bundling. The script embeds and installs both the Solar Forge `.svg` source and multi-resolution `.ico` app/shortcut icon, and re-running the same `irm ... | iex` command updates an existing installation cleanly while reusing installed dependencies.

---

## Building from Source

### Prerequisites

- CMake >= 3.24 and a C++20 compiler (GCC or Clang)
- Qt 6.8+ (`Core`, `Gui`, `Widgets`, `Network`, `DBus`, `Test`)
- `libksysguard` 6.0+ (optional on Linux: development headers + Qt6 `KSysGuard` CMake config + `libsensors` dev files + `ksystemstats` at runtime; when absent, `CMakeLists.txt` automatically builds with the native Linux `/proc` telemetry backend, or pass `-DGHOSTTY_UNION_ENABLE_KSYSGUARD=OFF`)
- `libghostty-vt` >= 1.0 (headers + `libghostty-vt.so.1`; discovered via `ghostty-vt-config.cmake` or `/usr[/local]/{include,lib}`)

#### Arch Linux (Native or WSL2)
```bash
sudo pacman -S --needed cmake base-devel qt6-base libksysguard ksystemstats libghostty-vt
```
*(Optional for shell integration and icons: `ghostty-shell-integration ghostty-terminfo ttf-firacode-nerd`. If you prefer to build `libghostty-vt` from source instead of using the repo package, omit `libghostty-vt` and follow the from-source steps below.)*

#### Fedora (41+, Native or WSL2)
```bash
sudo dnf install cmake gcc-c++ make git curl tar xz qt6-qtbase-devel libksysguard-devel lm_sensors-devel ksystemstats
```
Then build and install `libghostty-vt` from source using the official Zig tarball matching `ghostty`'s `build.zig.zon` (`minimum_zig_version`, e.g. `0.17.0`+) as shown below.

#### Debian (12/13+) / Ubuntu (24.04 LTS / 25.04+, Native or WSL2)

The easiest method on **all** Debian and Ubuntu releases (including **Ubuntu 24.04 LTS** and **Debian 12**, where `apt` ships Qt 6.4 and KF5 `libksysguard`) is the automated installer above — it automatically uses native `apt` Qt 6.8+ and Qt6 `libksysguard` on Debian 13+ / Ubuntu 25.04+, or provisions Qt 6.8+ via `aqtinstall` + native Linux `/proc` telemetry on Ubuntu 24.04 LTS / Debian 12.

For manual builds on **Debian 13 (Trixie)+ / Ubuntu 25.04+ / 26.04 LTS**:
```bash
sudo apt update
sudo apt install cmake build-essential git curl xz-utils pkg-config libgl-dev libxkbcommon-dev libdbus-1-dev qt6-base-dev libksysguard-dev libsensors-dev ksystemstats
```
- **`libsensors-dev` is required when linking Qt6 `libksysguard-dev` (even in WSL2):** `KSysGuard::SystemStats` links against `libsensors.so` at build time, and Debian/Ubuntu do not always pull `libsensors-dev` in automatically with `libksysguard-dev`.
- **Ubuntu 24.04 LTS / Debian 12 manual builds:** Install the base toolchain (`cmake build-essential git curl xz-utils pkg-config libgl-dev libxkbcommon-dev libdbus-1-dev libxcb-cursor0`), install Qt 6.8+ (e.g., via `aqtinstall`), and pass `-DCMAKE_PREFIX_PATH="<qt-prefix>;$HOME/.local"` to CMake — `CMakeLists.txt` automatically ignores Plasma 5 `libksysguard` and uses the native Linux `/proc` telemetry backend.
- **Do not use `apt install zig`:** Debian/Ubuntu repositories ship older Zig releases (e.g. `0.14.x`), which fail to compile `ghostty` (`main` requires the Zig release declared in `build.zig.zon`, e.g. `0.17.0`+). Fetch the exact official Zig tarball from `ziglang.org` as shown in the next section.

#### macOS (Apple Silicon & Intel)
```bash
brew install cmake qt@6
```
Build `libghostty-vt` from `ghostty-org/ghostty` using the official Zig tarball matching `build.zig.zon`:
```bash
zig build -Demit-lib-vt -Doptimize=ReleaseFast --prefix "$HOME/.local"
```
Then configure and build `ghostty-union` (no KDE / `libksysguard` required):
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6);$HOME/.local"
cmake --build build -j"$(sysctl -n hw.ncpu)"
ctest --test-dir build --output-on-failure
```

#### Windows 10/11 (Native PowerShell / ConPTY)
Requires **Visual Studio 2022** (C++20 workload) or **MinGW-w64**, **CMake >= 3.24**, **Qt 6.8+** (installed via Qt Online Installer or `aqtinstall`), and **`libghostty-vt`** built from `ghostty-org/ghostty` with the official Zig release matching `build.zig.zon`:
```powershell
# In ghostty checkout (builds libghostty-vt into C:\ghostty-vt):
zig build -Demit-lib-vt -Doptimize=ReleaseFast --prefix C:\ghostty-vt

# In ghostty-union checkout (no KDE / libksysguard required):
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.8.3\msvc2022_64;C:\ghostty-vt"
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```
On launch, `ghostty-union.exe` automatically spawns **PowerShell 7** (`pwsh.exe`) if installed, falling back to **Windows PowerShell** (`powershell.exe`) and then `%COMSPEC%` (`cmd.exe`) over native Windows **ConPTY**.

### Building `libghostty-vt` from Source

Needed on **Fedora**, **Debian**, and **Ubuntu** (and optional on **Arch** if not installing the `libghostty-vt` package). Works identically on native Linux and WSL2:

```bash
git clone https://github.com/ghostty-org/ghostty.git
cd ghostty

# Download the exact official Zig tarball matching build.zig.zon (e.g. 0.17.0+).
# Avoid distro packages such as `apt install zig` (0.14.x), which cannot build ghostty.
ZIG_VERSION="$(sed -n 's/.*\.minimum_zig_version[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' build.zig.zon | head -n 1)"
test -n "$ZIG_VERSION"
ARCH="$(uname -m)" # x86_64 or aarch64
rm -rf "/tmp/zig-${ZIG_VERSION}" && mkdir -p "/tmp/zig-${ZIG_VERSION}"
curl -fsSL "https://ziglang.org/download/${ZIG_VERSION}/zig-${ARCH}-linux-${ZIG_VERSION}.tar.xz" \
  | tar -xJ --strip-components=1 -C "/tmp/zig-${ZIG_VERSION}"
export PATH="/tmp/zig-${ZIG_VERSION}:$PATH"
zig version

rm -rf /tmp/libghostty-vt-stage
zig build -Demit-lib-vt -Doptimize=ReleaseFast --prefix /tmp/libghostty-vt-stage
sudo cp -a /tmp/libghostty-vt-stage/. /usr/local/
sudo ldconfig
```

To install `libghostty-vt` without `sudo` into `~/.local` instead:
```bash
zig build -Demit-lib-vt -Doptimize=ReleaseFast --prefix "$HOME/.local"
```
Then pass `-DCMAKE_PREFIX_PATH="$HOME/.local"` when configuring `ghostty-union` below (and ensure `~/.local/lib` is in your runtime linker path or `CMAKE_INSTALL_RPATH`).

### WSL2 / WSLg Notes

`ghostty-union` runs inside **WSL2 with no Linux desktop environment** as long as **WSLg** is enabled (default on Windows 11 and modern Windows 10 WSL2):

- **WSL2 Debian/Ubuntu install order (for humans or coding agents):**
  1. Install the `apt` prerequisites above — specifically including **`libsensors-dev`** (required by `KSysGuard::SystemStats` at link time even though WSL2 lacks hardware temperature sensors) along with `curl` and `xz-utils`.
  2. Build and install `libghostty-vt` using the **official Zig tarball** matching `ghostty`'s `build.zig.zon` (`minimum_zig_version`, e.g. **`0.17.0`+**) via `https://ziglang.org/download/${ZIG_VERSION}/zig-$(uname -m)-linux-${ZIG_VERSION}.tar.xz` — **do not** run `apt install zig` (installs `0.14.x`, which fails).
  3. Return to the `ghostty-union` checkout and run **Configure, Build, and Test** followed by **Install Binary & Desktop Entry** below.
- **No `zsh`, Ghostty, KDE Plasma, or `ksystemstats` required:** It launches `$SHELL` (falling back to `/bin/bash` → `/bin/zsh` → `/bin/sh` if `$SHELL` is unset) and falls back to `TERM=xterm-256color` when Ghostty terminfo/shell-integration is absent.
- **Telemetry bar in WSL2:** Without a running `ksystemstats` daemon on session D-Bus, CPU/RAM/GPU/NET throughput cards show `--` while the terminal, clock, and IP readouts work normally. Hardware temperature sensors and `/proc/driver/nvidia/gpus` are typically unavailable inside the WSL2 VM.
- **Qt backend toggle under WSLg:** If Wayland window decorations or HiDPI scaling look off under WSLg, launch with `QT_QPA_PLATFORM=xcb ghostty-union` (or `QT_QPA_PLATFORM=wayland`).
- **Opening links in Windows:** Install `wslu` so `xdg-open` delegates `Ctrl+Click` URLs to your Windows browser.

### Configure, Build, and Test

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

The test suite runs headlessly using `QT_QPA_PLATFORM=offscreen` and covers key encoding, live/mocked telemetry cards, multi-GPU hotplug, split trees and drag-and-drop rearrangement, tab modals, links, `OSC 7` PWD tracking, Ghostty surface parity, and leaked TUI mode sanitization.

To build as an OS-packaged binary without mobile handoff, `libsodium`, `ghostty-uniond`, or `relay/` targets, pass `-DGHOSTTY_UNION_PACKAGED=ON` with `-DGHOSTTY_UNION_PACKAGE_MANAGER=<pacman|apt|rpm|homebrew|winget>`:

```bash
cmake -S . -B build-packaged -DCMAKE_BUILD_TYPE=Release \
  -DGHOSTTY_UNION_PACKAGED=ON -DGHOSTTY_UNION_PACKAGE_MANAGER=pacman
cmake --build build-packaged -j"$(nproc)"
```

### Install Binary & Desktop Entry

User-local install (`~/.local/bin/ghostty-union`, `~/.local/share/applications/ghostty-union.desktop` with resolved absolute `Exec=`/`TryExec=`, and `hicolor` fallback icon):
```bash
cmake --install build --prefix ~/.local
kbuildsycoca6 --noincremental 2>/dev/null || true
```

Or install system-wide via CMake:
```bash
sudo cmake --install build --prefix /usr/local
```

---

## CLI Usage

```bash
ghostty-union                         # Launch and restore saved session layout (or open in current dir)
ghostty-union --config /path/to/config.toml # Load an explicit TOML configuration file
ghostty-union --no-restore            # Launch a fresh window without restoring saved session layout
ghostty-union --no-update-check       # Skip the startup check for newer releases
ghostty-union -d /path/to/dir         # Launch fresh in a specific working directory
ghostty-union --working-directory ~   # Long flag equivalent
ghostty-union -t solar-forge          # Override terminal theme for this window (solar-forge | ollie)
ghostty-union --theme ollie           # Long flag equivalent
ghostty-union --profile pwsh          # Launch a fresh window with a specific shell profile (e.g. zsh, pwsh, wsl:Ubuntu)
ghostty-union --shell /usr/bin/pwsh   # Launch a fresh window with an explicit shell executable/command
ghostty-union --version               # Print installed version and exit
ghostty-union --help                  # Show CLI options
```

---

## Repository Layout

```text
.
├── CMakeLists.txt           # CMake build (C++20, Qt6 6.8+, KSysGuard, libghostty-vt 1.0+)
├── ghostty-union.desktop.in # FreeDesktop launcher template (configured with absolute Exec= path)
├── scripts/
│   ├── install.sh           # Automated Linux (Arch/Fedora/Debian/Ubuntu/openSUSE/WSL2) & macOS installer
│   ├── update.sh            # Linux & macOS auto-updater (installed as ghostty-union-update)
│   ├── install.ps1          # Automated Windows 10/11 PowerShell installer (winget + aqtinstall + Zig + windeployqt + icons)
│   └── update.ps1           # Windows 10/11 PowerShell auto-updater (waits for file unlock + calls install.ps1)
├── assets/
│   ├── ghostty-union.svg    # Solar Forge scalable vector application icon
│   ├── ghostty-union.ico    # Multi-resolution Windows icon (16..256px generated from SVG)
│   └── ghostty-union.rc     # Win32 icon resource embedding ghostty-union.ico into ghostty-union.exe
├── src/
│   ├── main.cpp             # Application entry point, --config / --version, & CLI parser
│   ├── AppConfig.{h,cpp}    # Immutable TOML AppConfig model, precedence merge, & palette resolver
│   ├── AppConfigParser.cpp  # Vendored toml++ parser and per-field schema validation
│   ├── AppConfigTemplate.cpp # Commented starter config.toml generator & atomic create-exclusive scaffold
│   ├── AppConfigWatcher.{h,cpp} # Opt-in 200ms debounced parent-dir watcher with SHA-256 dedup
│   ├── ConfigBannerWidget.{h,cpp} # Non-blocking dismissible Solar Forge config diagnostics banner
│   ├── ConfigHelp{Content,Widget}.{h,cpp} # Live Quick Guide, 50-action Key Map, 12-section TOML Reference, & dockable guide
│   ├── ContextMenuBuilder.{h,cpp} # Shared Solar Forge Config & Help context submenu builders
│   ├── KeybindRegistry.{h,cpp} # 50-action cross-platform keybind resolver, matcher, & conflict detector
│   ├── KeybindChord.cpp     # Key chord tokenizer, shifted-key/Backtab normalization, & formatters
│   ├── KeybindPresets.cpp   # Auto-detected conflict-free OS/DE presets (default/kde/gnome/windows/macos)
│   ├── MainWindow.{h,cpp}   # Window shell, tabs, +/▾ shell picker, unified event-filter dispatch, & modals
│   ├── ShellProfile.{h,cpp} # Cross-platform shell profile catalog, WSL/Lxss parsers, & CLI resolver
│   ├── ShellProfileDiscovery.cpp # Native OS shell & Windows Lxss Registry auto-discovery
│   ├── ShellProfileConfig.cpp # profiles.json merge/validation & QSettings default profile persistence
│   ├── ShellLauncher.{h,cpp} # Pure cross-platform launch plan compiler, Win32 quoting, & history/CWD policies
│   ├── ShellLauncherCwd.cpp # Shell-aware initial/live/restored CWD and cross-namespace WSL/Windows sanitization
│   ├── UpdateChecker.{h,cpp} # SemVer release checker, throttle state, & script path resolution
│   ├── StatsBarWidget.{h,cpp} # 74px live telemetry cockpit bar (ksystemstats + NET/VPN/clock)
│   ├── Vpn{Types,Backend,Manager,Parsers,CardPainter,PopupStyle,PopupWidget}.* & {Linux,MacOs,Windows}VpnBackend.* # Cross-platform multi-WireGuard VPN menu & per-tunnel traffic indicators
│   ├── TerminalTabPane.{h,cpp} # Dynamic split tree, drag-and-drop swap/dock/detach, zoom
│   ├── TerminalWidget.{h,cpp}  # libghostty-vt surface, PTY, renderer, OSC 133;D sanitization
│   ├── TerminalVtConfig.{h,cpp} # libghostty-vt options, bounded OSC 52/5522 clipboard, & terminfo probe
│   ├── Workspace{Model,Store,Codec,Registry}.* # Locked 0600 workspaces.json store, codec, & live multi-window sync
│   ├── WorkspaceSetupDialog.{h,cpp} & SavedCommandsDialog.{h,cpp} # Solar Forge preset & Common Commands modals
│   ├── Command{Filter,Tracker}.{h,cpp} & PaneCommandOverlay.{h,cpp} # Fail-closed OSC 133 capture & per-pane overlays
│   ├── ShellIntegrationScripts.{h,cpp} # Opt-out Zsh/Bash OSC 133 & per-pane history wrapper scripts
│   ├── TerminalLink{,Launcher}.{h,cpp} & KeyMap.{h,cpp} # Links, direct-argv opener, & Qt->Ghostty key mapping
│   └── Theme.h              # Solar Forge chrome & terminal palettes (Solar Forge, Ollie)
├── third_party/tomlplusplus/ # Vendored MIT-licensed toml++ v3.4.0 single-header parser
├── libs/proto/              # Pure C++20 framing, Noise XX/IK crypto, snapshot codec, & resync state machine
├── daemon/                  # Opt-in persistent session daemon (ghostty-uniond) & local IPC server
├── relay/                   # Stateless blind WebSocket relay container (ghostty-union-relay, zero plaintext access)
├── mobile/android/          # Android companion app (io.github.andrewk4758.ghosttyunion; Kotlin/Compose + JNI libghostty-vt)
├── PRIVACY.md               # Public Android companion app privacy policy
├── docs/mobile-handoff.md   # End-to-end mobile handoff, relay self-hosting, Android build, & security guide
├── docs/play-store-release.md # Google Play signing, compliance verification, & publishing checklist
└── tests/                   # QtTest suites: config, keybinds, config_ui, config_reload, help_guide, workspace_{store,ui}, command_tracker, vpn, smoke
```
