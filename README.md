<div align="center">

<img src="assets/readme-banner.svg" alt="MicFilter: less background noise in calls and recordings" width="100%">

[![Download for Windows](https://img.shields.io/badge/Download-Windows_x64-0d9488?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/dean6609/mic-filter/releases/latest/download/MicFilter-Setup.exe)
[![Download for Linux](https://img.shields.io/badge/Download-Linux_AppImage-0d9488?style=for-the-badge&logo=linux&logoColor=white)](https://github.com/dean6609/mic-filter/releases/latest/download/MicFilter-Linux-x86_64.AppImage)
[![Download for macOS](https://img.shields.io/badge/Download-macOS_Apple_Silicon-0d9488?style=for-the-badge&logo=apple&logoColor=white)](https://github.com/dean6609/mic-filter/releases/latest/download/MicFilter-macOS-arm64.zip)
[![Latest release](https://img.shields.io/github/v/release/dean6609/mic-filter?style=for-the-badge&color=1e293b)](https://github.com/dean6609/mic-filter/releases/latest)

**Your voice without the background noise.**<br>
MicFilter removes fan hum, keyboard clicks and room noise from your microphone.<br>
Everything runs locally on your PC. Nothing is ever recorded or uploaded.

[How it works](#how-it-works) · [Windows](#windows) · [Linux](#linux) · [macOS](#macos) · [Controls](#everyday-controls) · [Good to know](#good-to-know)

</div>

## How it works

<img src="docs/images/how-it-works.svg" alt="Your microphone picks up voice and background noise. MicFilter removes the noise on your PC. Your apps receive just your voice." width="100%">

On **Windows**, MicFilter installs as a native audio effect on the microphones you pick. Every app using those mics gets cleaned sound automatically. There is nothing to configure inside each app. Your setup stays saved across restarts.

On **Linux and macOS**, MicFilter runs as a lightweight terminal app. Open it and pick your microphone. Your apps receive the cleaned voice through a virtual microphone while the window stays open.

## Windows

1. Download and run **[MicFilter-Setup.exe](https://github.com/dean6609/mic-filter/releases/latest/download/MicFilter-Setup.exe)**. Accept the administrator prompt when asked.
2. **Pick your microphones.** If you only have one mic, setup continues on its own. With multiple mics, type their numbers to toggle them and press **Enter**.
3. **Follow the on-screen summary.** Only reconnect your mic or restart Windows if setup tells you to.

**Updating or adding another mic?** Just run the latest installer. Your saved settings and existing mics stay intact.

> [!NOTE]
> The installer is not code-signed yet. Windows SmartScreen may warn you on first launch. Pick **More info → Run anyway**. You never need to disable Windows security features.

## Linux

> [!NOTE]
> Linux and macOS builds are still experimental in 0.7. They pass all automated engine tests on every release. Real-world reports on physical mics are always welcome.

Requires **x86_64** with **PipeWire** or **PulseAudio**.

1. Download **[MicFilter-Linux-x86_64.AppImage](https://github.com/dean6609/mic-filter/releases/latest/download/MicFilter-Linux-x86_64.AppImage)**.
2. **Run it however you prefer.** Open it with an AppImage manager like **CachyOS Package Installer** or **Gear Lever** to add a menu entry. Or launch it straight from a terminal:
   ```bash
   chmod +x MicFilter-Linux-x86_64.AppImage
   ./MicFilter-Linux-x86_64.AppImage
   ```
3. **Pick your microphone** with the arrow keys and press **Enter**. MicFilter creates **MicFilter-Microphone** and sets it as your default input so most apps pick it up right away.

Closing the window restores your previous default microphone. If MicFilter ever gets force-closed, reopening it puts your previous default mic back too.

## macOS

Requires **Apple silicon**.

1. Install the free **[BlackHole 2ch](https://existential.audio/blackhole/)** audio driver once (`brew install blackhole-2ch`).
2. Download **[MicFilter-macOS-arm64.zip](https://github.com/dean6609/mic-filter/releases/latest/download/MicFilter-macOS-arm64.zip)** and extract it. Double-click **MicFilter.command**.
3. **Pick your microphone** in MicFilter. Then choose **BlackHole 2ch** as your microphone inside your call or recording apps.

## Everyday controls

### Windows tray icon

The microphone icon near your clock starts with Windows. **Left-click** it to turn noise reduction on or off. **Right-click** it for all other options.

<img src="docs/images/tray-menu.svg" alt="MicFilter tray menu showing Voice sound, Silence between words, Original microphone sound, Microphone activity, Add or update microphones, and Exit and turn off noise reduction." width="100%">

| Option | What it does |
| --- | --- |
| **Voice sound** | **Natural** (default, untouched) · **Clear** (gentle clarity, less boom) · **Broadcast** (more even volume) · **Deep** (body for lower voices, same pitch) |
| **Silence between words** | **Off** is recommended. **Balanced** and **Strict** quiet pauses further but can clip very soft words. |
| **Original microphone sound** | **0%** gives the cleanest audio. **15%** keeps a bit of room tone for a more natural feel. |
| **Microphone activity** | Verifies that noise filtering is actively running on your microphone. |
| **Exit and turn off noise reduction** | Closes the tray icon and switches filtering off. |

Filtering runs inside Windows Audio. The tray icon is just for changing settings and checking status. Any change you make applies to all microphones using MicFilter.

### Linux and macOS shortcuts

Your choices are remembered automatically between runs.

| Key | Action |
| --- | --- |
| `Space` | Turn noise reduction on or off |
| `v` | Switch voice sound (**Natural**, **Clear**, **Broadcast**, **Deep**) |
| `s` | Adjust silence between words |
| `o` | Toggle original microphone sound mix |
| `m` | Switch to another microphone |
| `q` | Quit and restore your default microphone |

## Good to know

- **Supported platforms.** Windows x64 (Intel/AMD), Linux x86_64 and macOS on Apple silicon. On Windows, USB and Bluetooth mics can work depending on the driver. Check [docs/validation.md](docs/validation.md) for tested setups.
- **Conflicting effects and missing `FxProperties` keys.** Setup keeps other audio effects intact (including modern `CompositeFX` chains) instead of overwriting them. Some generic USB class-driver mics (especially on Windows 10) also do not get an `FxProperties` key from their driver. Setup detects both before making any changes, never alters Windows registry permissions, and offers **Virtual Microphone mode** (`MicFilter-Setup.exe --virtual-mic`) to route cleaned audio through a user-installed Windows virtual audio cable driver. Run `MicFilter-Setup.exe --diagnose` for a privacy-safe read-only compatibility report.
- **RAW and exclusive capture.** Apps that open a microphone in RAW or exclusive mode bypass all Windows audio effects including MicFilter.
- **After a Windows or driver update.** If an update resets your microphone driver and removes the filter, run the installer again. Your saved settings stay right where you left them.
- **Uninstalling on Windows.** Go to **Settings → Apps → Installed apps → MicFilter → Uninstall**. Every microphone is restored to its original state.

## Build it yourself

MicFilter builds completely offline on your own computer. Windows uses a pinned portable compiler and Linux/macOS use your system compiler. No cloud services or repo permissions are required.

- Build commands and source map: [CONTRIBUTING.md](CONTRIBUTING.md)
- Audio path and stored settings: [docs/architecture.md](docs/architecture.md)
- Release history: [CHANGELOG.md](CHANGELOG.md)
- Working with coding assistants: [AGENTS.md](AGENTS.md)

## License

[GPL-3.0](LICENSE). Built with [RNNoise](https://github.com/xiph/rnnoise) and the SpeexDSP resampler (BSD licenses) plus [miniaudio](https://miniaud.io) (public domain / MIT-0).
