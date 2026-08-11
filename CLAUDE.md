# How to help in this repo

Normal working repo. Write code freely.

If you have also read `~/repos/deckbridge/CLAUDE.md`, note that its no-code tutoring constraint is
scoped to that project alone and has no force here. The two solve a similar problem under
deliberately different constraints; `README.md` explains why.

## State

Architecture settled and built: a virtual loopback **driver** (`driver/`) plus a capture **helper**
(`helper/`) that holds the microphone grant the driver cannot get. `README.md` explains the split;
`PLUGIN.md` records why the single-plug-in design was killed (TCC, spike S3). The next real work
needs the iD14 plugged in — see the Status section of `README.md` and sections C–E of
`QUESTIONS.md`.

## Conventions

- C against system CoreAudio. No third-party dependencies — if one seems necessary, say so before
  adding it.
- `make` builds driver + helper; `make tests` builds the verifiers. Installing touches the system
  (sudo, restarts coreaudiod) — hand those commands to Ross rather than assuming they ran.
- Simplest thing that works; no speculative abstraction
- Comments explain *why*, never *what*. Default to none.

`QUESTIONS.md` tracks every unknown and what hardware each needs. Update status there as answers
land; it is the record of why the design is what it is.
