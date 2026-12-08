# Validation and compatibility

## Automated checks

`build.ps1 -RunTests` checks exact bypass, direct RNNoise equivalence at 48 kHz, variable callbacks, dry/wet alignment against the measured model delay, click-free gate fades, the -20 dB floor around speech and its click-free fade, more than 35 dB of noise reduction away from speech, voice preset EQ, compression, limiting and click-free preset changes, in-place buffers, silence, resampling continuity, voice fundamental preservation, toggle reset, COM aggregation, reference counts, format negotiation and buffer bounds.

The tested rates are 8, 16, 22.05, 44.1, 48, 96 and 192 kHz; tested channel counts are 1, 2, 4 and 8. These check the processing implementation, not every audio driver.

`package.ps1 -RunTests` checks all ten embedded components, isolated extraction, Windows loading all seven compressed icon sizes, automatic single-input selection without stdin, rejection of a sole conflicting or missing-`FxProperties` input (including offering Virtual Microphone mode), privacy-safe `--diagnose` output without device GUIDs, persistent console selection (multiple inputs, toggling, invalid answers, unavailable inputs, keep/continue/cancel), the compact native tray menu (including Virtual microphone submenu) and PowerShell 5.1-compatible scripts. Scripted stdin exercises the real microphone prompts without a voice prompt. Registry tests use disposable HKCU fixtures and do not affect real devices.

The tray's real window procedure is tested against private controls: reopening preserves both on and off, while exit disables filtering. Startup registration/uninstall use a private registry fixture. APO tests also pin the reported major/minor version to the installer registration and verify mode-aware effect discovery, enabled/disabled lists, change-event signaling and unsubscribed handle cleanup.

`tests/installer-tests.ps1` verifies PowerShell 5.1 syntax, UTF-8 BOMs, version consistency, targeted registry updates/restores, `CompositeFX` conflict detection and `Use-StreamEffect` selection (slot 15 discovery proxy), `Disable_SysFx` detection (including non-DWORD safety), missing-`FxProperties` guidance without key creation, folder cleanup and non-elevated failure reporting. `tests/multi-device-tests.ps1` executes the installer against private HKCU keys and temporary files, substituting only elevation, process and hardware/shortcut boundaries. It checks legacy-backup migration, idempotent installation on two inputs, saved disabled/Deep settings, modern SFX versus legacy slot-2 selection, migration from an existing legacy-only backup, typed restoration of previous streaming modes, protection against concurrent foreign SFX changes, successful updates and capture-failure rollback while another process holds read/write handles on both settings files, conflict preservation (including `CompositeFX` chains), batch rejection when an endpoint lacks `FxProperties` without altering other inputs or creating keys, capture-failure rollback of a selected batch, individual removal, Virtual Microphone mode (`-VirtualMicOnly`) leaving `MMDevices` and COM/APO untouched, and full uninstall (including per-user `Bridge` cleanup). APO tests initialize two synthetic endpoint property stores and verify that each input's processing increments only its own telemetry. Bridge tests verify brand-agnostic virtual output ranking, loopback prevention, base-computer/null container safety, `SessionGate` 1.5 s debounce, HKCU config persistence/cleanup, and the miniaudio null-backend engine. DSP checks include low-fundamental retention and mud/treble control for Deep, restrained Clear brightness, compression, limiting, all eight linked channels and switching all four presets.

## Linux and macOS

`build.sh --test` runs the same portable DSP and resampling checks (`tests/dsp_tests.cpp`) plus `micfilter --self-test`: atomic settings saves, remembered default-microphone recovery, a damaged settings file, desktop shortcut quoting, the mono engine and the audio ring, without opening a microphone. The pull-request workflow runs this on Linux x86_64 and macOS arm64, and the full Windows checks on Windows.

The terminal app has **not** been checked with a physical microphone on Linux or macOS. Creating the virtual microphone, capture, the level meters, BlackHole routing and listening quality all need a physical check on each system before compatibility is claimed. ARM builds use RNNoise's portable C path because the vendored subset has no NEON kernels.

## Physical checks

Installation and voice capture have been checked with a Wavo POD on Windows x64. This is test hardware, not a brand restriction. More devices need physical checks before specific driver compatibility can be claimed.

A Windows Bluetooth hands-free input was also checked at 16 kHz mono after migrating from an ignored LFX association to SFX. Capture succeeded and its own APO callback/filtered-frame counters increased. Disabled capture produced no filtered frames; re-enabling resumed processing. The selected hands-free function restarted without rebooting Windows. These checks establish processing on that tested route, not subjective voice quality.

Simultaneous physical capture on multiple microphones, Windows Virtual Microphone mode (with a physical USB microphone lacking `FxProperties` and a Windows virtual audio cable driver on Windows 10 22H2 and Windows 11, checking latency, clock drift, on-demand privacy indicator and listening quality), and revised voice profiles still need a physical installation/listening check. Isolated tests do not establish subjective voice quality or compatibility with every driver. Regression fixtures ensure that Microsoft's discovery-only proxy and driver metadata remain intact through install/uninstall and do not cause false conflicts; actual processing effects still block installation.

Use a shared capture application with effects enabled, verify growing APO counters, and listen to actual speech. Check consonants, quiet word endings, pauses and the intended dictation app. Counters alone do not establish voice quality.

| Observation | Meaning |
| --- | --- |
| Capture opens | Windows accepts this capture configuration. |
| Received frames grow | The application receives audio packets. |
| APO callbacks grow | Windows runs the installed effect. |
| Filtered frames grow | The enabled processing path runs. |
| Voice sounds clear | Listening confirms quality for this voice and setup. |

RAW and exclusive-mode applications can bypass system effects. Manufacturer effect chains may conflict with this association. The installer preserves those chains and explains the conflict instead of overwriting them.

Native x64 Windows is required; ARM64 audio hosts cannot load this x64 APO. The executable is unsigned, so Windows may show an unknown-publisher prompt. No security-policy changes are required or performed.
