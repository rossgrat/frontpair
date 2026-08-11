# Investigation: a self-contained AudioServerPlugIn

**Question:** can a single installed driver replace the whole userspace chain — no `frontpair`
binary, no BlackHole, no aggregate device? Install it, pick it as Zoom's mic, done.

**Verdict: NO — killed by spike S3 on 2026-08-11.** A HAL plug-in *can* call the client API (S2
passed), but it cannot get audio out of a hardware input device: macOS delivers digital silence.
TCC microphone consent is keyed to an application bundle identifier, and the driver host has none
and cannot acquire one. **A userspace component holding a microphone grant is mandatory** for any
design that captures the iD14. See "S3 result" below; the original investigation follows it for
the record.

## What it would be

One bundle, `frontpair.driver`, in `/Library/Audio/Plug-Ins/HAL/`. It publishes a 2-channel,
48 kHz input device named `frontpair`. Internally — inside the driver process, no helper — it
acts as a CoreAudio client of the iD14: it runs an IOProc capturing iD14 inputs 11+12 into a ring
buffer, and serves that buffer as its own channels 1+2 when Zoom reads.

```
iD14 loopback (in 11+12) ──► frontpair.driver (capture thread ► ring buffer ► ReadInput) ──► Zoom
```

Signal chain length: one. Deleted: the `frontpair` CLI program, BlackHole, the aggregate device,
and every question in `QUESTIONS.md` sections A and B.

## Why this was presumed impossible

Apple's `AudioServerPlugIn.h` (macOS 26.5 SDK, lines 34–36) says:

> An AudioServerPlugIn operates in its own process separate from the system daemon. First and
> foremost, an AudioServerPlugIn may not make any calls to the client HAL API in the
> CoreAudio.framework. This will result in undefined (but generally bad) behavior.

Capturing the iD14 *is* the client HAL API. Taken at face value, that kills the self-contained
design and forces the plugin + helper-daemon split that Loopback and
[mac-virtual-mic-bridge](https://github.com/marcohefti/mac-virtual-mic-bridge) use.

## Why it works anyway

**Evidence 1 — the prohibition is violated successfully in shipping software.**
[ProxyAudioDevice](https://github.com/briankendall/proxy-audio-device) is a HAL plugin that
forwards its audio to another real device — device enumeration, `AudioDeviceCreateIOProcID`,
`AudioDeviceStart`, all from inside the driver, no helper process. It ships via Homebrew and
MacPorts and is maintained through macOS ≥ 14.4. Its discipline is a comment in
`ProxyAudioDevice.cpp` (~line 4936):

> Any initialization that involves calling CoreAudio APIs must be done here in a separate thread
> from the rest of the driver. Otherwise we'll get deadlocks!

HAL client calls never run on the host's threads — always on the plugin's own dispatch queue.
That one rule is the entire trick.

**Evidence 2 — the process architecture defused the deadlock.** The historical danger was that
plugins loaded *into* `coreaudiod`, so a plugin calling the HAL API meant the daemon calling
itself. Verified on this machine (`ps aux`, 2026-08-11): every plugin now runs in its **own
sandboxed process** —

```
_coreaudiod  419  /usr/sbin/coreaudiod
_coreaudiod  518  Core Audio Driver (BlackHole2ch.driver)
_coreaudiod  534  Core Audio Driver (ZoomAudioDevice.driver)
_coreaudiod  533  Core Audio Driver (ParrotAudioPlugin.driver)
```

A HAL client call from `frontpair.driver`'s process is just another IPC client of `coreaudiod`,
not re-entrancy. This also shrinks the blast radius: a crash kills the plugin's host process, not
the system's audio daemon. (Assumed, not yet observed: that the host process is relaunched after
a crash.)

**Evidence 3 — the sandbox allows what we need.** The same header explicitly permits plugins to
communicate with other processes (declared mach services), use IOKit user clients, and use the
network. ProxyAudioDevice declares none of these and still reaches `coreaudiod` as a client on
modern macOS — empirically, the client connection is not blocked. Must be re-verified on 26.5
(spike S2 below); this is the load-bearing unknown.

## The clock payoff

The deep reason to want capture *inside* the driver: `GetZeroTimeStamp` is where a virtual device
invents its clock. BlackHole free-runs on `mach_absolute_time()`, which is exactly why it drifts
against the iD14 and why the aggregate design needs macOS drift correction.

A plugin that is itself capturing the iD14 can instead derive its timeline **from the iD14's own
IOProc timestamps**. One clock, zero drift, by construction — not corrected, *absent*. The ring
buffer then only smooths scheduling jitter, not rate mismatch, and can be small.

Fallback if that proves subtle: free-run and keep a slack buffer, ProxyAudioDevice-style. Its
issue tracker shows the cost — users tuning buffer sizes and occasionally restarting audio
([issue #19](https://github.com/briankendall/proxy-audio-device/issues/19)).

## S3 result — the design-killing experiment

Measured 2026-08-11, macOS 26.5.2, plug-in installed and capturing `BuiltInMicrophoneDevice`:

| Where the identical capture code ran | Result |
|---|---|
| Inside `frontpair.driver` host process | `SILENT 1000 callbacks, 512000 frames, peak 0.000` — twice, once with deliberate loud noise in the room |
| Ordinary CLI launched from the terminal | `samples=288256 nonzero=282015 peak=0.022132` — ambient noise alone |

The IOProc is not broken: 1000 callbacks × 512 frames = exactly 10 s at 48 kHz. Buffers arrive on
time and every sample in them is zero. `AudioDeviceCreateIOProcID` and `AudioDeviceStart` both
return `noErr` — macOS does not report an error, it substitutes silence.

Confirmed the door is shut every way it can be knocked on:

- **Declaring intent in the driver bundle fails.** Adding `NSMicrophoneUsageDescription` and
  `NSAudioCaptureUsageDescription` to `frontpair.driver`'s `Info.plist` (2026-08-11) changed
  nothing — still `SILENT peak 0.000`. The host can't attribute the declaration to a promptable
  identity, so it is ignored.
- **Granting it administratively is impossible by design.** In an MDM/PPPC configuration profile,
  Microphone and Camera can only be *denied*, never *allowed* — Apple deliberately requires a
  local user click. No profile, no MDM, and no root write to the SIP-protected `TCC.db` can
  pre-grant mic access to any process. ([multiple MDM vendor docs, 2026-08-11]).

Mechanism, confirmed rather than inferred:

- `tccd` logged **nothing** during either capture window — no denial is recorded because no
  prompt is possible.
- `TCC.db` stores microphone grants keyed by **bundle identifier**: `com.mitchellh.ghostty`,
  `us.zoom.xos`, `com.pioneerdj.rekordboxdj`, `com.audient.id`, and so on. The control passed
  because a CLI inherits the grant of the terminal that launched it.
- The plug-in runs inside `com.apple.audio.Core-Audio-Driver-Service.helper`, an Apple-signed
  system process running as `_coreaudiod`. It is absent from that table, System Settings offers no
  way to add a daemon, and `TCC.db` is SIP-protected.

**Consequence.** Every route from the microphone to Zoom passes through a hardware input on the
iD14 — the mic is analog on input 1 and the sum arrives on loopback inputs 11+12. Reading any of
them is a microphone-class capture. The plug-in therefore cannot be the component that reads the
interface, no matter how the rest is arranged. Nothing in `PLUGIN.md`'s design survives this, and
no variation of it does either.

**Consequence for the fallback design too:** the CLI in `README.md` passed only by inheriting the
terminal's grant. Run from `launchd` as a login item it would have no grant and would capture
silence exactly like the plug-in. To run unattended it must be a real `.app` bundle with
`NSMicrophoneUsageDescription` so it can hold a grant of its own — or be launched from a terminal
each session.

## Chosen architecture: loopback driver + capture helper

Decided 2026-08-11 after S3. This is BackgroundMusic's and Loopback's shape, now derived from
first principles rather than copied.

```
iD14 loopback (in 11+12) ──► frontpaird (helper, holds mic grant) ──► frontpair.driver output
                                                                              │ loopback
                                                                              ▼
                                                                    frontpair.driver input ──► Zoom
```

- **`frontpair.driver`** — a BlackHole-derived 2-in/2-out loopback, stripped to the minimum. It is
  purely virtual (apps write its output, the same frames appear on its input), so it never touches
  hardware and never trips TCC. The S2/S3 `probe.c` capture code is removed — it was a spike, and
  capture moves to the helper. **Strip completed and verified 2026-08-11:** removed all controls
  (volume/mute/pitch/clock-source and the ~1,000-line control-property family), the hidden Device2
  mirror, every sample rate but 48 kHz, the name-format machinery, the unused icon property, and
  box settings persistence; identity now lives in the source and the Accelerate/vDSP dependency is
  gone. 4,626 → 3,219 lines, binary 89K → 70K, warning-free (BlackHole shipped 8). Kept
  deliberately: the box object (acquire/name/identify) and the get/set nominal-sample-rate path —
  both mandatory CoreAudio device-contract surface, not vestigial. Loopback verified: a 440 Hz
  sine written to the output returned on the input at full amplitude.
- **`frontpaird`** — a small user-space helper that holds the microphone grant. It captures iD14
  inputs 11+12 and writes them to `frontpair.driver`'s output; the driver loops them to its input;
  Zoom reads the input. The transport between helper and driver is CoreAudio itself — no custom
  IPC. This is essentially the already-working `scratchpad/miccheck.c` control with its output
  side pointed at `frontpair` instead of a peak meter.
- Why the helper *can* hold a grant where the driver can't: it runs in the user's GUI login
  session (a LaunchAgent, not a system daemon), so macOS will show it the one-time prompt and
  remember the answer.

Drift returns here — the helper reads the iD14 clock and writes the virtual device's host-timed
clock, two independent clocks — but latency is irrelevant on the Zoom send path, so a slack buffer
(README "hard problem") is adequate for v1. This is the same clock-domain lesson `deckbridge`
targets.

## Risks

| # | Risk | Standing |
|---|---|---|
| R1 | macOS 26.5 sandbox blocks the HAL client connection from the driver host process | Load-bearing; spike S2 kills or confirms in an afternoon |
| R2 | "Undefined behavior" is Apple's escape hatch — any macOS update may break it, with no recourse | Accepted; ProxyAudioDevice has survived years of updates |
| R3 | TCC: capturing an input device from the driver host may require mic consent no UI ever prompts for | **CONFIRMED FATAL 2026-08-11.** Exactly this. See "S3 result" |
| R4 | iD14 unplugged / sleep-wake mid-capture needs listener + reconnect logic — the part mac-virtual-mic-bridge exists to solve | Known cost, deferable; v1 may just require replug-then-restart-audio |
| R5 | Iteration loop is `sudo killall coreaudiod` per install; a wedged driver can require the same to recover | Cost of doing business; keep BlackHole installed as fallback during development |
| R6 | Unsigned local build refuses to load | BlackHole loads ad-hoc-signed locally per its own build docs; verify in S1 |

## Build strategy: sculpt down from BlackHole

Decided 2026-08-11. Start from a **BlackHole fork** (one GPLv3 C file, 4,626 lines, last commit
2026-08-10) and *delete until minimal*, rather than assemble from scratch. Rationale: Apple's own
do-nothing example (`NullAudio.c`) is ~90% of BlackHole's size by statement count (1,493 vs 1,686
semicolons; 490 vs 532 property case labels) — the bulk is the mandatory property protocol, not
features. Property-switch bugs are silent ("device appears but sounds wrong"), so inherit
BlackHole's battle-tested answers and keep the device working after every cut, instead of writing
~500 cases blind and debugging them through `coreaudiod` logs.

Rejected: from-scratch or NullAudio-skeleton (re-types the floor, nothing testable until nearly
done, NullAudio needs bring-forward from archived docs); [libASPL](https://github.com/gavv/libASPL)
(C++17, a dependency, wrong stack); AudioDriverKit (entitlement gated on individual Apple
approval, and cannot capture another device either).

### Identity (set first, spike S1)

BlackHole exposes exactly the right knobs as `#ifndef`-guarded defines (`BlackHole.c:152-220`) —
no UI or runtime config exists to strip. Set: `kDriver_Name "frontpair"`, `kPlugIn_BundleID`
(reverse-DNS of grattafiori.dev), `kDevice_HasInput true`, `kDevice_HasOutput false`,
`kHas_Driver_Name_Format false`. Bundle: `frontpair.driver`, new UIDs so it never collides with
the real BlackHole, which stays installed as the fallback device throughout development.

### Strip list (spike S1, after it loads once unmodified)

In deletion order, each cut followed by rebuild + reload + device still listed in
`system_profiler SPAudioDataType`:

1. **Device2 / "Mirror" device** — second hidden device, 77 references (`kObjectID_Device2`).
2. **Output side** — `kObjectID_Stream_Output`, output Volume/Mute controls, the
   `WriteMix` branch of `DoIOOperation`, output property cases. We are input-only: a microphone.
3. **Loopback ring buffer** — `gRingBuffer` and friends (`BlackHole.c:4338-4382`); replaced later
   by the capture ring. `ReadInput` returns silence in the interim — still a valid, testable mic.
4. **Pitch/ClockSource controls** (`kObjectID_Pitch_Adjust`, `kObjectID_ClockSource`) and input
   Volume/Mute if nothing misbehaves without them.
5. **Format surface** — advertise exactly one format: 48 kHz, Float32, 2ch. Rate lists and format
   switches collapse to one entry.

Expected end state: one C file around 2,500–3,000 lines, still recognizably BlackHole-derived
(GPLv3; BlackHole's copyright and license notice retained).

### Capture module (spikes S2–S3)

New file, `capture.c`, plain C, patterned on ProxyAudioDevice's `shared/AudioDevice.cpp`
(enumeration by UID, `AudioDeviceCreateIOProcID`/`AudioDeviceStart` lifecycle at its lines
183–216, property listeners for device arrival/removal). Rules learned from their code:

- **Never call the HAL client API on a host thread.** All capture setup/teardown happens on our
  own dispatch queue (`ProxyAudioDevice.cpp:4936` — "Otherwise we'll get deadlocks!").
- Target the iD14 **by UID prefix, not name** — UID is stable across renames; discover it in S4
  and hardcode it. Fall back to substring match on "iD14" for first bring-up.
- iD14 IOProc copies its input channels 11+12 into a lock-free ring; `ReadInput` drains it.
- Device-arrival listener re-attaches capture when the iD14 appears; absent iD14 = silence, not
  an error (R4's v1 answer).

### Clock (spike S5)

`GetZeroTimeStamp` (`BlackHole.c:4392`) currently free-runs on `mach_absolute_time()`. Phase 1
keeps that plus a slack ring — correct but drift-prone over hours. Phase 2 derives the timeline
from the iD14 IOProc's `AudioTimeStamp`s so both ends of the ring advance on one clock — drift
absent by construction. Keep phases separate; phase 1 is shippable.

### Build / install / iterate loop

`xcodebuild` on the fork's existing project (target renamed), ad-hoc signed — BlackHole's own
README documents local build + `sudo` copy to `/Library/Audio/Plug-Ins/HAL` +
`sudo killall -9 coreaudiod` as the whole install. Wrap install+restart in a `make install` so
iteration is one command. Verify each cycle with `system_profiler SPAudioDataType` and
`log stream --predicate 'sender == "frontpair"'`.

## Spikes, cheapest-first

| # | Proves | Needs |
|---|---|---|
| S1 | A renamed BlackHole fork builds, signs ad-hoc, loads on 26.5, appears in Zoom's device list | laptop only |
| S2 | **R1:** a thread inside the plugin can enumerate HAL devices and log them | laptop only |
| S3 | **R3:** the plugin can open a real input device, start an IOProc, and log samples | laptop only (MacBook mic stands in for the iD14) |
| S4 | End to end: iD14 11+12 → ring buffer → Zoom hears it | iD14 + rekordbox |
| S5 | Clock slaving: timeline from iD14 timestamps, hour-long soak, zero drift | iD14 + rekordbox |

S1–S3 need no hardware and settle every architectural unknown. If S2 or S3 fails, the
self-contained design is dead on this OS and the honest fallback is the aggregate design in
`README.md` — which is why that design stays documented.

## Relationship to the rest of this repo

The aggregate + CLI design in `README.md` is demoted to fallback, kept because it has no R1/R2/R3
exposure. `QUESTIONS.md` sections A and B become moot if S1–S3 pass. Sections C (signal
correctness), D (microphone), E (soak), F (operability) apply to both designs unchanged.
