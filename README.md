# frontpair

Moves the Audient iD14's hardware loopback from inputs **11+12** to the **first channel pair** of a
virtual device, so Zoom can use it as a microphone.

That's the whole program. It is not a learning project — see "Relationship to deckbridge" below.

## The problem

Zoom reads only channels 1+2 of whatever input device it is given, and offers no channel picker
(true of Teams and Discord too). The iD14 MkII will happily sum a microphone and the rekordbox
master in its own hardware mixer, but it publishes that sum on **inputs 11+12**, which Zoom can
never reach.

Nothing needs to be mixed, resampled, or processed. The bytes are already correct. They are just
at the wrong channel offset.

## Prerequisite

**An XLR microphone plugged into iD14 input 1 or 2.** This is the whole reason the tool is simple:
the mic and the DJ master meet inside the iD14's mixer, on one clock, and arrive at loopback
already summed. Not yet purchased as of 2026-08-10 — the shortlist was a Rode PodMic (XLR, ~$99).

Without a mic on the interface, this tool does nothing useful and `deckbridge` is the relevant
project instead.

## Signal flow

```
XLR mic ─► iD14 input 1 ─┐
                         ├─ iD14 hardware mixer ─► loopback (inputs 11+12) ─► [frontpair] ─► BlackHole 1+2 ─► Zoom mic
rekordbox master (DAW) ──┘
```

The summing already happens in the iD14. `frontpair` only relocates the result.

The loopback source is chosen via the `LB` badge in the iD Mixer's master section. Available
sources: DAW 1+2, DAW 3+4, DAW 5+6, Master Mix, Cue A, Cue B. Whichever is chosen must **exclude
`DAW 1+2`** — that is Zoom's own output, and including it sends participants their own voices back.

## Design

> **2026-08-11:** superseded as the primary plan by a self-contained HAL plugin — see
> `PLUGIN.md`. The designs below are retained as the fallback if the plugin's spikes fail; they
> have no dependence on undocumented behavior.

Two approaches. The first is strongly preferred and is the reason this is a small program.

### Aggregate device (preferred)

Create a macOS Aggregate Device containing the iD14 and BlackHole 2ch, with drift correction
enabled on BlackHole. Both support 48000 Hz, so a common nominal rate exists — verified via
`kAudioDevicePropertyAvailableNominalSampleRates` on 2026-08-10:

| Device | Supported sample rates (Hz) |
|---|---|
| Audient iD14 MkII | 44100, 48000, 88200, 96000 |
| BlackHole 2ch | 8000 … 768000 |

An aggregate concatenates channels into one stream on one clock. The program then opens a single
device, reads input channels 11+12, and writes them to the BlackHole output channels in the same
callback. No cross-device streaming, no ring buffer, no drift handling in userspace — macOS does
the drift correction.

This is a genuine memcpy in a callback.

### Two independent streams (fallback)

Open the iD14 and BlackHole as separate devices and shuttle between them through a ring buffer.

Worth being clear that this reintroduces a real problem: BlackHole has no crystal and is timed off
the host clock, so it drifts against the iD14 exactly like any two independent devices. A generous
buffer defers the symptom; it does not remove it. If the aggregate approach works, this one is
strictly worse.

## Open questions — verify before writing anything

1. **Can Zoom still select BlackHole as its microphone while BlackHole is a member of an
   aggregate device?** This is the load-bearing assumption. macOS generally permits a subdevice to
   be opened individually, but that is *assumed*, not verified. If it fails, the aggregate design
   collapses and the fallback is required. Test this first — it costs one aggregate device and one
   Zoom launch.
2. Does the iD14 expose all 12 input channels through the aggregate, or only the first 8?
3. Does opening the aggregate disturb the iD14's own mixer or the rekordbox output path? The
   monitoring path must stay untouched.
4. Does BlackHole need to be the clock master, or the iD14?

Question 1 gates the entire design. Do not write code before answering it.

## Scope

**In scope** — read a fixed channel pair, write it to a fixed output pair, run headless.

**Out of scope** — GUI, configuration beyond constants, mixing, gain, resampling, device hot-plug,
arbitrary channel counts.

## Environment

Established 2026-08-10; re-verify, hardware and OS drift.

- macOS 26.5.2 (Darwin 25.5.0), Apple Silicon
- Audient iD14 **MkII** — 12 in / 6 out. Loopback on inputs 11+12, MkII only.
- BlackHole 2ch at `/Library/Audio/Plug-Ins/HAL/BlackHole2ch.driver`
- rekordbox 7, DDJ-FLX4 as MIDI controller, rekordbox audio device is the iD14
  (Master → DAW 5+6, Cue → DAW 3+4)

## Stack

C, built with `clang` against the system CoreAudio frameworks. No dependencies, no package
manager, nothing to pin.

The aggregate design makes this unusually direct: because input and output live on the *same*
device, `AudioDeviceCreateIOProcID` hands both buffer lists to one callback on one clock. No
AudioUnit graph, no `AudioConverterRef`, no ring buffer. The callback body is a bounds-checked
copy.

```
clang -O2 -Wall -Wextra frontpair.c -o frontpair \
  -framework CoreAudio -framework CoreFoundation
```

## Relationship to deckbridge

`~/repos/deckbridge` solves the same end goal — DJ master plus voice into Zoom — under a harder
constraint: no hardware purchase, which forces the mic to be the C920 webcam. The webcam supports
only 16000/24000/32000 Hz and the iD14 only 44100 and up, so no common rate exists, aggregation is
impossible, and the mixing and resampling must happen in userspace across three independent clocks.

That difficulty is the point there. deckbridge is a learning project with a strict no-code-from-AI
rule in its `CLAUDE.md`.

**That rule does not apply here.** This tool exists because buying a microphone makes the hard
problem disappear, and what remains is not worth learning from.
