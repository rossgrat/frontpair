# frontpair

Use an audio interface's hardware loopback as the microphone in Zoom, Teams, or Discord.
The default input is the Audient iD14's channels 11+12.

## Install and route audio

```sh
brew install --cask rossgrat/tap/frontpair
```

Allow microphone access when macOS asks, then select `frontpair` as the call's microphone.
In iD Mixer, point the loopback source (`LB`) at the mix you want to share.
Exclude `DAW 1+2`, which carries the call's output. Including it sends participants their own voices back.
For music in Zoom, enable Original Sound and high-fidelity music mode, and disable echo cancellation.

The capture helper reads the interface and feeds a virtual loopback driver.
The driver follows the interface's measured rate without resampling.
The [design record](PLUGIN.md) explains the split; [hardware checks](QUESTIONS.md) track remaining validation.

## Develop

```sh
make
make tests
make pkg
```

`make tests` runs the index check and builds the signal tools.
Installation and removal require administrator access and restart `coreaudiod`, interrupting audio.
Use `make install-pkg` to install a built package or `make uninstall` to remove it.

Device selection and channel constants are in [helper/frontpaird.c](helper/frontpaird.c).
Read logs with:

```sh
log show --last 10m --debug --predicate 'subsystem == "dev.grattafiori.frontpair"'
```

GPLv3. The driver derives from [BlackHole](https://github.com/ExistentialAudio/BlackHole); see [its license](driver/LICENSE.BlackHole).
