# frontpair

Shares an audio interface's hardware loopback into Zoom, Teams, or Discord as a microphone.

Conferencing apps read only channels 1+2 of whatever input device you give them, with no channel
picker. The Audient iD14 will happily sum a microphone and a DJ master in its own hardware mixer,
but it publishes that sum on inputs **11+12**, where no conferencing app can reach it. frontpair
moves it somewhere they can.

## Install

```sh
brew install --cask rossgrat/tap/frontpair
```

macOS prompts once for microphone access — approve it, or frontpair carries silence. Then pick
**frontpair** as your microphone.

For music, turn on Zoom's **Original Sound / high-fidelity music mode** and turn echo cancellation
off, or its voice processing gates the audio. Zoom's codec is the quality ceiling; frontpair itself
is bit-exact.

## How it works

```
mic ─────────┐
             ├─ iD14 mixer ─► loopback ─► frontpaird ─► frontpair.driver ─► your call
DJ master ───┘                (in 11+12)   (helper)      (virtual device)
```

Two pieces, because macOS requires it:

- **`frontpair.driver`** — a virtual loopback device. Apps write its output; the same frames appear
  on its input, which is what your call reads.
- **`frontpaird`** — a login agent that captures the interface and writes it to the driver.

A HAL driver cannot capture audio itself: it runs in a sandboxed system process that can never hold
a microphone grant, so macOS feeds it digital silence. Only a normal app you approve can capture.
`PLUGIN.md` records the experiment that established this.

The two devices run on independent clocks, so the helper measures the interface's true rate and
pushes it to the driver, which then ticks at that rate. Drift is absent rather than corrected — no
resampling anywhere. The helper follows the interface's sample rate (44.1 or 48 kHz, whichever your
DJ app sets) and waits for the interface when it is unplugged.

## Configure

Everything is constants at the top of `helper/frontpaird.c`:

| | |
|---|---|
| `kInputDeviceMatch` | substring of the interface name; survives re-plugging |
| `kInputFirstChannel` | `10` — zero-based, so the iD14's inputs 11+12 |
| `kOutputDeviceUID` | the virtual device to feed |
| `kChannels`, `kRingFrames` | stereo, and the ring buffer's slack |

Point the interface's loopback (the `LB` badge in the iD Mixer) at a mix holding what you want to
share. It must **exclude `DAW 1+2`** — that is the call's own output, and including it echoes
participants back to themselves.

## Develop

```sh
make            # driver + helper
make tests      # unit tests, plus the loopcheck/readcheck signal tools
make pkg        # installer package
make uninstall  # remove everything
```

Logs go to the unified log, not a file:

```sh
log show --last 10m --debug --predicate 'subsystem == "dev.grattafiori.frontpair"'
```

The periodic line reports the measured rate and the ring fill. A fill that holds steady is the
clock sync working.

## License

GPLv3. The driver is derived from [BlackHole](https://github.com/ExistentialAudio/BlackHole).
