# Driver and capture helper

Frontpair uses a virtual loopback driver and a user-session capture helper.
The helper holds the microphone permission needed to read hardware input.
It writes audio to the driver's output; call software reads the same audio from the driver's input.

The helper measures the interface's rate and passes it to the driver.
This keeps both sides on the interface's clock without resampling.
The implementation lives in [helper/frontpaird.c](helper/frontpaird.c) and [driver/frontpair.c](driver/frontpair.c).

## Why capture stays outside the driver

An August 11, 2026 experiment on macOS 26.5.2 tested capture inside an AudioServerPlugIn.
Enumeration and capture callbacks worked, but hardware input contained only silence.
The same capture code worked from a terminal with microphone permission:

| Capture process | Recorded result |
| --- | --- |
| Driver host | `SILENT 1000 callbacks, 512000 frames, peak 0.000` |
| Terminal-launched CLI | `samples=288256 nonzero=282015 peak=0.022132` |

Adding `NSMicrophoneUsageDescription` and `NSAudioCaptureUsageDescription` to the driver bundle did not change the result.
The driver ran under `com.apple.audio.Core-Audio-Driver-Service.helper`, without a promptable application identity.

The selected helper is an `.app` bundle with `NSMicrophoneUsageDescription`, launched in the user's login session.
A terminal-launched CLI can inherit its terminal's permission; that observation alone does not establish unattended capture.

## Driver foundation

The driver derives from [BlackHole](https://github.com/ExistentialAudio/BlackHole) to retain the CoreAudio property protocol.
The project removes unused controls and keeps the virtual input/output loopback and required device properties.
Retain the GPLv3 copyright and license notices when editing the driver.

The earlier aggregate-device and capture-inside-driver proposals are historical alternatives.
Use [QUESTIONS.md](QUESTIONS.md) for outstanding checks against the implemented helper/driver design.
