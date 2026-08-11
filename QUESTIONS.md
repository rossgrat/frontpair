# Open questions

**2026-08-11:** the self-contained plug-in is dead — S1 and S2 passed, **S3 failed** (TCC; see
`PLUGIN.md`). A userspace component holding a microphone grant is mandatory, so sections A and B
are live again. One new question, gating everything:

| # | Question | Status |
|---|---|---|
| **A0** | How does the capturing process obtain a microphone grant when not launched from a terminal? | **answered:** a user-session LaunchAgent `.app` with `NSMicrophoneUsageDescription`; prompts once on first capture, grant persists across reboots. A system daemon cannot. |

Also answered along the way, free of charge: **A5** — yes, TCC consent is required to capture, and
it attaches to the launching **application bundle**, not to the binary. A CLI inherits the grant of
whatever launched it.

Every question that has to be answered before "plug in a microphone and it works" is a true
statement. Each is tagged with what it needs.

- **[free]** — needs nothing; answerable with the laptop alone
- **[iD14]** — needs the interface plugged in
- **[iD14+rbx]** — needs the interface plus rekordbox playing a track
- **[mic]** — genuinely needs the microphone in hand

Status is updated as they are answered. Nothing here is answered yet.

---

## A. Does the aggregate design work at all? [free]

This whole section is testable today, without the interface. If A1 or A3 fails, the preferred
design in `README.md` collapses and the program becomes much larger — so these come first.

| # | Question | Status |
|---|---|---|
| A1 | Can another app select BlackHole as its input device while BlackHole is a member of an aggregate device? **Gating.** | open |
| A2 | Can `frontpair` hold the aggregate open at the same time Zoom holds BlackHole open? Or does the aggregate claim BlackHole exclusively? | open |
| A3 | BlackHole works by looping its *output* to its *input*. If we write to BlackHole's output channels **through the aggregate**, does a separate app reading BlackHole's input see it? **This is the mechanism the whole design rests on.** | open |
| A4 | Create the aggregate programmatically (`AudioHardwareCreateAggregateDevice`), or have it made once in Audio MIDI Setup and just look it up by name? | open |
| A5 | Does a CLI binary need TCC microphone consent to open an input stream, and does that consent attach to the binary or to the terminal that launched it? | open |

A1 and A3 can be answered with BlackHole plus the built-in speakers. No interface required.

## B. Does the iD14 behave inside an aggregate? [iD14]

| # | Question | Status |
|---|---|---|
| B1 | Does the iD14 expose all 12 input channels through an aggregate, or does it truncate? | open |
| B2 | Can rekordbox and our aggregate hold the iD14 **simultaneously**? rekordbox already has it open during a set. | open |
| B3 | Does joining an aggregate disturb the iD Mixer, the monitoring path, or the headphone cue? The zero-latency monitoring path must stay untouched. | open |
| B4 | Which device should be clock master — iD14 or BlackHole? Does drift correction on the non-master subdevice actually engage? | open |
| B5 | Everything settles at 48000 Hz, confirmed? BlackHole currently reports 44100. | open |
| B6 | There are already aggregates named `rekordbox Aggregate Device` and `DJ Zoom` on this machine. Do they conflict, and is `DJ Zoom` ours to reuse or delete? | open |

## C. Is the signal actually correct? [iD14+rbx]

| # | Question | Status |
|---|---|---|
| C1 | Do inputs 11+12 carry the loopback signal, and is the channel order right (11 = L, 12 = R)? | open |
| C2 | Does the level survive the trip unchanged — no clipping, no unexpected attenuation? | open |
| C3 | Is it stereo the whole way, or does something collapse it to mono? | open |
| C4 | Does the chosen loopback source exclude `DAW 1+2`? Including it echoes Zoom participants back to themselves. | open |

## D. The microphone [mostly answerable early]

The claim worth defending: **the microphone answers almost nothing.** The iD14 sums the mic and
the DJ master in its own hardware mixer before either reaches loopback, so proving that an analog
input on channel 1 reaches the loopback bus proves the mic path. What source produced that analog
signal is irrelevant to the program.

| # | Question | Status |
|---|---|---|
| D1 | Does an analog signal on iD14 input 1 reach the selected loopback source? **Answerable now with the FLX4's RCA output as a stand-in** — same jacks the FLX4 used before the switch to USB. | open |
| D2 | Does 48V phantom power need to be on for the intended mic, and does enabling it change anything downstream? Dynamic mics like the PodMic do not need it. | open |
| D3 | Mic vs. music relative level — which iD Mixer faders set the balance a Zoom participant hears? | open |
| D4 | Is 58 dB of iD14 gain enough for the chosen mic? PodMic is a dynamic mic and needs a lot. | open |

D1 is the one that matters and it does not need the mic. D2–D4 are gain staging on the interface's
front panel, not program behavior.

## E. Does it survive a real set? [iD14+rbx]

| # | Question | Status |
|---|---|---|
| E1 | One-hour run: does drift correction hold, or does it click? | open |
| E2 | What happens when the iD14 is unplugged mid-run? Clean exit or crash? | open |
| E3 | Does it survive Zoom starting and stopping, and Zoom switching devices underneath it? | open |
| E4 | Does it survive the display sleeping / the machine idling? | open |

## F. Operating it

| # | Question | Status |
|---|---|---|
| F1 | Launch by hand before a set, or run as a login item? | open |
| F2 | How does it report that it is working — meters, silence, a log line? Diagnosing "Zoom hears nothing" needs an answer. | open |

---

## Order of attack

1. **A1, A3, A2** — free, and they decide the architecture. Do not write the main loop first.
2. **A5, A4** — free, shapes the build.
3. **B1–B6** — first session with the interface plugged in.
4. **D1** — same session, using the FLX4 RCA output as the mic stand-in.
5. **C1–C4** — same session, with rekordbox playing.
6. **E1–E4** — soak test once it works.

If steps 1–5 all pass, buying a microphone is a no-op: it plugs into a path already proven end to
end by a different analog source.
