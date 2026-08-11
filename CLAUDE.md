# How to help in this repo

Normal working repo. Write code freely.

If you have also read `~/repos/deckbridge/CLAUDE.md`, note that its no-code tutoring constraint is
scoped to that project alone and has no force here. The two solve a similar problem under
deliberately different constraints; `README.md` explains why.

## Before writing anything

Answer open question 1 in `README.md` — whether Zoom can select BlackHole as its microphone while
BlackHole belongs to an aggregate device. The entire design depends on it and it has not been
verified. Test it, don't assume it.

## Conventions

- C against system CoreAudio. No third-party dependencies — if one seems necessary, say so before
  adding it.
- Simplest thing that works; no speculative abstraction
- Comments explain *why*, never *what*. Default to none.

`QUESTIONS.md` tracks every unknown and what hardware each needs. Update status there as answers
land; it is the record of why the design is what it is.
