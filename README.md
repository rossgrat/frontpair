# frontpair

Shares the Audient iD14's hardware loopback — a microphone and DJ master already summed on inputs
**11+12** — into Zoom, Teams, or Discord as a microphone.

It is two pieces:

- **`frontpair.driver`** — a minimal virtual loopback audio device (a stripped-down BlackHole).
  Apps write its output; the same frames appear on its input. Zoom reads that input.
- **`frontpaird`** — a small helper that captures iD14 inputs 11+12 and writes them to the driver's
  output. It holds the microphone permission the driver cannot.

It is not a learning project — see "Relationship to deckbridge."

## The problem

Zoom reads only channels 1+2 of whatever input device it is given, and offers no channel picker
(true of Teams and Discord too). The iD14 MkII sums a microphone and the rekordbox master in its
own hardware mixer, but publishes that sum on **inputs 11+12**, which Zoom can never reach.

## Why two pieces, not one plug-in

The obvious design is a single driver that captures the iD14 itself. It cannot work: a HAL driver
runs inside a sandboxed system process with no microphone TCC grant and no way to obtain one — so
macOS feeds it digital silence. Verified 2026-08-11; the full investigation is in `PLUGIN.md`.

A microphone grant can only attach to a normal application the user approves locally. So capture
lives in `frontpaird` (a login-item app that prompts once), and the driver stays a pure virtual
device that never touches hardware. This is BackgroundMusic's and Loopback's architecture, arrived
at here from first principles.

## Signal flow

```
XLR mic ─► iD14 in 1 ─┐
                      ├─ iD14 mixer ─► loopback (in 11+12) ─► frontpaird ─► frontpair.driver ─┐
rekordbox master ─────┘                                      (holds grant)    (loopback)      │
                                                                                              ▼
                                                                            frontpair input ─► Zoom
```

The summing happens in the iD14; `frontpaird` relocates the result and the driver presents it where
Zoom looks. The helper measures the iD14's true clock and pushes it to the driver, so frontpair
ticks at the iD14's rate and the ring between the helper's two callbacks never drifts — no
resampling. Latency is irrelevant on the send path, so the ring runs generously primed.

The loopback source is chosen with the `LB` badge in the iD Mixer's master section (DAW 1+2, DAW
3+4, DAW 5+6, Master Mix, Cue A, Cue B). It must **exclude `DAW 1+2`** — Zoom's own output — or
participants hear themselves back.

## Build & run

```
brew install --cask rossgrat/tap/frontpair   # driver + helper + login agent
```

The installer starts the helper and macOS prompts once for microphone access — approve it. The
helper captures the interface, so without that grant it runs but carries silence. It restarts at
every login from then on, and waits for the interface rather than exiting when it is unplugged.

It logs to the unified log, not to a file:

```
log show --last 10m --debug --predicate 'subsystem == "dev.grattafiori.frontpair"'
```

The periodic line reports the measured interface rate and the ring fill; a fill that holds steady
is the clock sync working.

Or from source: `make pkg && make install-pkg`. `make install` reinstalls just the driver while
iterating; `make` builds both components without installing.

Then pick **frontpair** as the microphone in Zoom, and enable **Original Sound / high-fidelity
music mode** with echo cancellation off — otherwise Zoom's voice processing gates the music.

`make tests` builds two tools: `loopcheck` (writes a sine to the driver, confirms it returns on the
input) and `readcheck <uid> [seconds]` (reports the signal on any device — point it at
`frontpair_UID`, or at the iD14 to confirm its loopback carries the master). `make uninstall`
removes everything.

## Configuration

The helper's entire config is the constants at the top of `helper/frontpaird.c`:
`kInputDeviceMatch` (substring of the interface's name, so it survives re-plugging),
`kInputFirstChannel` (10 = the iD14's inputs 11+12), `kOutputDeviceUID`, `kChannels`, and
`kRingFrames`.

## Prerequisite

**An XLR microphone in iD14 input 1 or 2.** The tool is simple because the mic and the DJ master
meet inside the iD14's mixer, on one clock, and reach loopback already summed. Shortlist: Rode
PodMic (XLR, ~$99). Without a mic on the interface, `deckbridge` is the relevant project instead.

## Status

Verified end to end with the iD14 on 2026-08-11: a rekordbox track on the master, routed to the
iD14 loopback (LB source = DAW 5+6), reached `frontpair`'s input as continuous audio (`readcheck`
→ SIGNAL PRESENT).

- **Driver** — minimal loopback, installed, loopback verified. Carries a settable custom clock
  property (`'fpck'`) that slaves its timeline to an externally supplied rate.
- **Helper** — bridges iD14 inputs 11+12 → `frontpair`, holds the mic grant, and **follows** the
  interface's sample rate (44.1/48k, whichever the DJ app sets) rather than forcing one. It measures
  the interface's true clock and pushes it to the driver, re-anchoring on any rate change or IO
  restart. Measured the iD14 at a steady 44105 Hz (its crystal is ~120 ppm fast) with the ring fill
  pinned flat — **drift absent, not corrected**.
- **Zoom** — confirmed: participants hear the master, with Original Sound / high-fidelity music
  mode on. Zoom's codec is the quality ceiling; the bridge itself is bit-exact.
- **Packaging** — a Cask installing a `.pkg` (not a formula: the driver needs a root install and a
  `coreaudiod` restart).
- **Packaged install** — verified: `brew install --cask` lands the driver, app, and login agent,
  macOS prompts for microphone access, and audio reaches `frontpair` with the helper running under
  launchd.
- **Remaining** — an hour-long soak to confirm the ring fill never wanders, and the mic path: with
  a mic on input 1, repoint the LB source at a mix containing both it and the master. No code
  changes needed for that; the iD14 sums in hardware.

## Environment

Established 2026-08-10, re-verify — hardware and OS drift:
- macOS 26.5.2 (Darwin 25.5.0), Apple Silicon
- Audient iD14 **MkII** — 12 in / 6 out, loopback on inputs 11+12 (MkII only)
- rekordbox 7, DDJ-FLX4 as MIDI controller, rekordbox audio device is the iD14
  (Master → DAW 5+6, Cue → DAW 3+4)

## Stack

C, built with `clang` against system CoreAudio. No dependencies, no package manager. The driver
is a derivative of BlackHole and is therefore GPLv3; see LICENSE.

## Relationship to deckbridge

`~/repos/deckbridge` solves the same end goal — DJ master plus voice into Zoom — under a harder
constraint: no hardware purchase, forcing the mic to be the C920 webcam. The webcam supports only
16000/24000/32000 Hz and the iD14 only 44100 and up, so no common rate exists, aggregation is
impossible, and the mixing and resampling must happen in userspace across three independent clocks.

That difficulty is the point there. deckbridge is a learning project with a strict no-code-from-AI
rule in its `CLAUDE.md`. **That rule does not apply here.** This tool exists because buying a
microphone makes the hard problem disappear, and what remains is not worth learning from.
