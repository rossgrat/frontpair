# Working agreements

This is an implementation project. Write code within the requested scope.
Deckbridge's tutoring restrictions apply only to Deckbridge.

Use C and system CoreAudio without third-party dependencies.
Discuss a dependency before adding one.
Use the simplest working design and avoid speculative abstractions.
Default to no comments. Necessary comments explain why, not what.

The capture helper holds microphone permission and feeds the virtual loopback driver.
Read [PLUGIN.md](PLUGIN.md) for the design decision and [QUESTIONS.md](QUESTIONS.md) for unresolved hardware checks.
Update those checks only when evidence answers them.

`make` builds the driver and helper. `make tests` runs the index check and builds signal tools.
Installation requires administrator access and restarts `coreaudiod`.
Give installation commands to Ross to run; do not assume they ran.
