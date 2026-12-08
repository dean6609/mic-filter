# Architecture

## Runtime

```mermaid
flowchart LR
  M[Selected microphone] --> W[Windows shared capture engine]
  W --> A[MicFilter APO]
  A --> R[SpeexDSP conversion to 48 kHz]
  R --> N[RNNoise]
  N --> B[Conversion to endpoint rate]
  B --> C[Recording or communication app]
  T[Tray or CLI controls] -. Shared state .-> A
```

The tray is a controller. Windows loads the DLL in its audio host when a capture application uses the configured endpoint. Enabled/disabled controls live in a shared file and survive reboots. Bypass copies the original samples without inference or resampling. At 48 kHz the adapter bypasses both resamplers.

The engine supports the Windows float32 processing format, 1–8 channels and 8–192 kHz. RNNoise always receives 480-sample frames at 48 kHz. Windows callback sizes can vary. Resamplers, network state, queues and scratch buffers are initialized before processing; the callback uses fixed storage and interlocked telemetry.

## Linux and macOS

```mermaid
flowchart LR
  M[Chosen microphone] --> C[Capture, 48 kHz mono]
  C --> N[Same engine: RNNoise and voice sound]
  N --> Q[Lock-free ring]
  Q --> P[Playback into the virtual device]
  P --> A[Apps choose the virtual microphone]
```

These systems have no per-microphone effect slot like the Windows APO, so MicFilter runs as a terminal app (`src/cli.cpp`) and filtering lasts while its window is open. miniaudio opens the chosen microphone and a playback stream; `src/cli_engine.h` runs `RateProcessor` in the capture callback and hands the result to the playback callback through a fixed ring. The two devices have independent clocks: playback starts once 20 ms is queued, and if the queue grows past 100 ms it skips back to that target instead of accumulating delay. Nothing in either callback allocates, locks or touches files.

On Linux, `src/cli_virtual_mic.h` asks the PipeWire/PulseAudio server (through `pactl`) for a null sink `micfilter_sink` and a remapped source `micfilter_mic` shown as "MicFilter-Microphone", remembers the previous default source in the settings file before switching, makes that source the default, and on exit restores the previous default, clears the saved name and unloads exactly the modules it loaded. Leftovers from a killed run are removed at the next start after restoring the saved previous default. On macOS the filtered voice is played into an installed BlackHole device, which apps select as their microphone; MicFilter never installs or changes a driver. Choices are saved atomically as text in `~/.config/micfilter/config` or `~/Library/Application Support/MicFilter/config`. `micfilter --install` only copies the binary to `~/.local/bin` and writes a menu entry under `~/.local/share/applications`.

## Processing details

The engine treats denormal floats as zero while it processes and restores the caller's floating-point mode on return (`DenormalGuard` in `src/platform.h`), so silence cannot slow the filters down. RNNoise output is 20 ms behind its input (overlap/add plus one delayed frame); with the 10 ms frame buffer the filtered path is 1440 samples late at 48 kHz. The original (dry) signal uses the same delay so partial mixes do not comb-filter. The optional voice gate fades in over 5 ms and out over 50 ms. Around speech a -20 dB share of the original signal (`kFloorGain` in `src/dsp.h`) is mixed in so word tails never drop into digital silence. It is held while RNNoise's voice probability reaches 0.6 and for 300 ms after, then fades out over 400 ms, so pauses get RNNoise's full noise reduction. The floor only adds the original signal; the voice itself always comes from RNNoise, so its fade cannot cut a word. Reported APO latency is 30 ms plus any resampler delay.

Voice presets (`src/voice.cpp`) run after the mix at 48 kHz. Natural leaves samples untouched. Clear uses a 65 Hz high-pass, a modest 280 Hz cut, restrained 3 kHz presence and a 0.5 dB air shelf. Broadcast uses a 60 Hz high-pass, slight warmth, low-mid cleanup and restrained presence; its linked compressor uses 2:1 above -20 dBFS and +3 dB makeup. Deep uses a 40 Hz high-pass to retain low fundamentals, a +1.2 dB low shelf, a 250 Hz cut and modest 2.2 kHz presence; compression is 1.6:1 above -18 dBFS with +1.5 dB makeup. Both compressors use a 6 dB soft knee, 12 ms attack and 200 ms release. All polished presets end in a soft limiter. Changes fade out and in over 10 ms each. No pitch shifting is performed.

## Installation and upgrades

The installer embeds the application, APO, scripts, quick-start instructions and licenses. With exactly one available `DEVICE_STATE_ACTIVE` capture endpoint and no other active inputs, setup selects it and continues automatically. Compatibility and capture checks still apply. With multiple active inputs, a simple colored console lists them with `[x]`/`[ ]` checks. Numbers toggle inputs, `A` selects all available inputs, Enter continues and `0` cancels. `setup_selection.h` validates the entire answer before changing checks, preserves earlier choices and rejects unavailable inputs. Existing inputs are preselected. No voice prompt is shown: new installations use Natural, and upgrades preserve the saved profile. One or repeated `--endpoint` arguments and the advanced `--preset` option allow noninteractive selection. The batch transaction receives a validated GUID list. Protected extraction and offline operation are unchanged.

Run the downloaded bootstrap again to add or update inputs. **Add or update microphones** in the tray explains the steps; the full installer/model payload is not duplicated in the program folder. A machine-wide mutex prevents concurrent bootstrap installation/uninstall transactions. Setup has no graphical control/event layer or extra UI runtime dependency.

Registration uses one APO processing interface: `IAudioProcessingObject`. RT, configuration and system-effect interfaces remain available through COM, but are not entries in `NumAPOInterfaces`. The factory supports aggregation with a nondelegating inner IUnknown. Mode-aware discovery implements `IAudioSystemEffects2`, reports the Windows noise-suppression effect only while enabled and signals subscribed change events from a background timer. The timer is stopped before controls are unmapped; no notification locks, allocation or event signaling occur in `APOProcess`.

Successful setup registers a machine-wide `Run` entry so the tray shows for interactive users when Windows starts. Full uninstall removes it. The tray provides a per-user fallback for older installs and removes a duplicate per-user entry when machine-wide startup exists. Startup and repeated application launches never toggle the saved enable state. The compact tray menu keeps voice/silence/mix submenus, per-input activity checks, setup guidance and exit; advanced maintenance remains available through scripts/CLI and Windows Installed apps.

An activity check launches a short hidden capture probe asynchronously and compares only the chosen input's telemetry. The tray stays responsive and never enables filtering for a probe or saves audio. Missing counters are not replaced by global activity from another microphone. Registry association and successful COM construction alone are not proof that the audio engine runs an effect.

Only selected endpoints' effect values are changed. Endpoints with modern SFX/MFX/EFX properties (including `CompositeFX` multi-string slots 13–15) use SFX (slot 5), with Default and Communications modes registered as `REG_MULTI_SZ`; a previous MicFilter legacy slot-2 association is removed to keep one processing position. Endpoints without modern properties keep the legacy post-mix (GFX) slot 2. Windows selects the modern graph when modern properties are present, so merely adding slot 2 beside a discovery-only EFX proxy (slot 7 or composite slot 15) cannot establish processing. Raw and exclusive capture retain Windows' bypass behavior. `installation.json` version 2 stores an array of original restore entries. The previous single-input format migrates without overwriting the original value. Optional `StreamValues` entries record original SFX and processing-mode values, existence and registry types before migration. Update rollback, individual removal and uninstall restore these values and validate concurrent foreign changes before writing. Reinstalling an existing input is idempotent; adding another keeps the rest. Unrelated processing APO slots (including modern `CompositeFX` multi-string slots 13–15) and endpoints missing a Windows-managed `FxProperties` key stop APO installation before effects are changed; MicFilter does not replace third-party APOs, create `FxProperties`, or change registry permissions. Setup and tray activity checks also inspect `PKEY_AudioEndpoint_Disable_SysFx` (`{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5`) so disabled Windows Audio Enhancements are reported explicitly, and `MicFilter-Setup.exe --diagnose` provides a read-only, privacy-safe report without elevation.

For microphones whose Windows driver never registers capture effects (such as inbox `wdma_usb.inf` USB microphones on Windows 10) or whose effect chain is already managed by another app, setup offers **Virtual Microphone mode** (`MicFilter-Setup.exe --virtual-mic`, `setup-install.ps1 -VirtualMicOnly`). It installs the tray application, shortcuts and Settings > Apps uninstall entry without touching `MMDevices` or registering an APO. In `src/win_bridge.cpp` and `src/win_bridge_session.h`, a dedicated MTA worker thread runs the same real-time-safe `cli_engine.h` pipeline (`miniaudio` WASAPI -> `RateProcessor` -> lock-free ring -> user-installed Windows virtual audio cable driver), blocks same-device feedback loops via `IDeviceTopology` / `DEVPKEY_Device_ContainerId` / interface matching (`src/bridge_logic.h`, ignoring all-zero and base-computer container GUIDs), and uses `IAudioSessionManager2` with a 1.5 s release debounce (`SessionGate`) so Windows only captures from the physical microphone while an app is actively listening on the virtual cable. Settings live per user under `HKCU\Software\MicFilter\Bridge` and are removed on uninstall; `state.bin` and `options.bin` keep their exact 64-byte ABI. Microsoft's discovery-only proxy (`{889C03C8-ABAD-4004-BF0A-BC7BB825E166}` in slot 7 or composite slot 15) is preserved and allowed: it reports hardware effects and does not process samples. Driver association metadata (`{9e6136e0-57ab-4949-b57a-3627be142855},100`) is also preserved and is not by itself evidence of a conflicting processing chain. See Microsoft's [effects discovery documentation](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/ksproperty-audioeffectsdiscovery-effectslist). Capture failure rolls back; absent MicFilter activity remains pending confirmation. The audio host and interactive users can write controls and telemetry; executable directories stay protected. A uniquely matching USB or Bluetooth hands-free media function can be restarted to rebuild the chain, using the selected endpoint's container identity. Other Bluetooth devices and the Windows audio service are not restarted. Other devices may require reconnection or a reboot.

Capture verification opens each selected input explicitly and checks received frames plus that endpoint's callback/filtered-frame counters. Every APO instance retains its own DSP/resampler state, so simultaneous inputs do not share buffers. Shared voice and enable/disable controls intentionally apply to all inputs. Setup snapshots both 64-byte settings files with read/write sharing so an active tray or audio host does not block upgrades. Settings are restored in place without replacing open files. Capture failure restores the selected batch, registration, original backups and saved controls. Capture without observed processing is pending confirmation. No audio recordings are saved.

Per-input telemetry uses `endpoints/<GUID>.bin`, with the same 64-byte layout as `state.bin` and only telemetry fields written by the APO. The endpoint property store in the documented `APOInitSystemEffects`/`APOInitSystemEffects2` initialization context supplies the GUID. Unknown initialization layouts keep global controls and audio processing but cannot confirm an endpoint; activity from another input is never substituted. The files are created and secured during installation and mapped before audio processing. See Microsoft's [initialization context](https://learn.microsoft.com/en-us/windows/win32/api/audioenginebaseapo/ns-audioenginebaseapo-apoinitsystemeffects2).

MicFilter 0.4 uses a new COM class identity to prevent cached pre-rename classes from hiding the new DLL. It recognizes the prior two class IDs during upgrade and preserves settings and the original restore backup. Runtime binaries use `%ProgramFiles%\MicFilter`. Fresh installations use `%ProgramData%\MicFilter`; an existing `%ProgramData%\WavoFilter\state.bin` is retained for compatibility if the new state file does not exist. This legacy name is storage compatibility, not microphone selection. Legacy tray windows, startup entries and the old desktop shortcut are handled during upgrade.

Each installed APO is a hash-named copy (`MicFilterAPO-<hash>.dll`) so audiodg.exe never has a loaded DLL overwritten. After a confirmed install, setup deletes the other copies, along with the WavoFilter program folder and class registrations once no endpoint references them. A file Windows audio still holds is queued with `MoveFileEx(MOVEFILE_DELAY_UNTIL_REBOOT)`.

## Uninstall

Setup registers `HKLM\...\Uninstall\MicFilter`, whose `UninstallString` is `MicFilter.exe --uninstall`. That command starts `install.ps1 -Action Uninstall` elevated and exits. The script waits for that process, closes any tray instance, then:

1. restores the effect slot on every capture endpoint that holds a MicFilter or WavoFilter class, using its original backup and clearing the slot only when no backup exists. Disconnected endpoints keep their registry keys, so they are restored too;
2. removes the COM/APO registrations (current and legacy) and the Settings > Apps entry, and restarts the matching USB device;
3. removes shortcuts, startup entries and the program and data folders (current and WavoFilter), queuing held files for deletion at restart.

`MicFilter.exe` removes per-user data (startup entry, `%LOCALAPPDATA%\MicFilter`), because the elevated script may run as a different administrator. `MicFilter-Setup.exe --uninstall` runs the same script from the installer payload if the program folder is damaged. The advanced `install.ps1 -Action Remove -EndpointGuid ...` command detaches one input and retains shared registration and controls while another microphone is attached. Removing the last input disables the filter and unregisters the effect; application files remain.

## Shared-state ABI

Keep the magic and version fields compatible. Total size: **64 bytes**.

| Offset | Type | Field |
| ---: | --- | --- |
| 0 | int32 | Magic |
| 4 | int32 | ABI version |
| 8 | int32 | Enabled |
| 12 | int32 | Voice probability threshold, per mille |
| 16 | int32 | Gate grace blocks |
| 20 | int32 | Wet mix, per mille |
| 24 | int32 | Channels |
| 28 | int32 | Endpoint sample rate |
| 32 | int32 | Processing supported |
| 36 | int32 | Producing process ID |
| 40 | int64 | APO callbacks |
| 48 | int64 | Filtered endpoint frames |
| 56 | int64 | Last callback tick |

### Options file

Options added after this ABI was fixed live in `options.bin` (64 bytes, same folder and permissions), so an effect DLL still loaded from an earlier version keeps reading a valid `state.bin` until Windows restarts. Offsets: 0 magic `0x504F464D`, 4 version 1, 8 voice preset (0 Natural, 1 Clear, 2 Broadcast, 3 Deep); the rest is reserved and zero. A missing or invalid options file means Natural. An older loaded DLL cannot use Deep until Windows reloads it; setup reports when a restart is required.

The producer ID and recent monotonic tick distinguish current callbacks from old data. Tests replace ProgramData in their own process and create a private fixture; they must never write installed telemetry.

## Engine provenance

- Werman v1.21: `4b0a6f76fc8bcfb5a3603ae2cb6619dfcb0e19f2`.
- Bundled RNNoise: `70f1d256acd4b34a572f999a05c87bf00b67730d`.
- miniaudio 0.11.26 (`vendor/miniaudio`), used by the Linux/macOS terminal app and Windows Virtual Microphone mode (not by `MicFilterAPO.dll`).
- SpeexDSP 1.2.1: `1b28a0f61bc31162979e1f26f3981fc3637095c8`, standalone float resampler with `RANDOM_PREFIX=micfilter`.
- APO interface declarations are written for this project in `src/apo_sdk.h` from Microsoft's public API reference; no Windows SDK headers are redistributed. Compile-time checks pin the struct layouts.
- `vendor/rnnoise` is the unmodified inference subset of RNNoise at the revision above; `vendor/rnnoise/SOURCE.md` lists what is kept. Training scripts, build-system files and the unused alternative model `rnnoise_data_little.c` are omitted.

The network and weights are unchanged. No personal training or automatic model download is implemented. Engine updates should pin a reviewed revision and repeat equivalence, streaming and physical voice checks.
