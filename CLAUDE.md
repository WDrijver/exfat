# exfat (exfat-handler) — project notes

This project is part of **Apollo Projects**: the central project
instructions (knowledge base first, lessons back to it, target Apollo V4,
toolchain ApolloCrossDev, the test devices, work style) apply here. This
file holds only what is specific to this project.

Read at the start of every session: `ROADMAP.md` (status, open
decisions) and `MEMORY.md` (working facts). The handler's code facts,
settled decisions and traps are in `AGENTS.md`; the Amiga build and
write bring-up are in `amiga/README.md`.

@AGENTS.md
@ApolloKnowledgeBase/AGENTS.md

## What this project is

`exfat-handler`, an exFAT file system handler for AmigaOS 3.2 on the V4,
built in `amiga/` on top of relan's exfat library (`libexfat/`). It
mounts through AmigaDOS on a block device (first target sagasd.device),
can run from ROM and reads, writes and formats (write support is always
built in since 1.4; there is no `WRITE` or `ROMREG` switch any more).

One repository: **WDrijver/exfat** (public, a fork of `relan/exfat`),
default branch `master`. The other branches (`cmake`, `trim`,
`unprivileged`, ...) are upstream's.

Related projects: sagasd.device (mounts exFAT cards through this
handler; inhibit/uninhibit contract), fat95, ApolloCD32 (exFAT cards
for CD32 titles), scsi (mounts exFAT partitions for it).

## Target (exception, see ROADMAP)

`amiga/` is V4 68k code and follows the hub rules. The rest of the tree
is upstream's portable C (FUSE module and utilities for Linux, macOS,
FreeBSD), plus `hosttest/` for host-side tests; keep it building there.

## Rules

- **Version:** `VERSION` in `amiga/Makefile` is the single source; bump it
  on every commit that changes the handler (AGENTS.md, "Versioning").
- **Test writes on scratch media.** All write phases are proven on
  hardware (AGENTS.md); new write code is still tried on a card that can be
  lost first.
- **ROM residency** has settled rules in AGENTS.md: read them before
  touching static data or the Resident.
- **Upstream:** changes to `libexfat/` that are not Amiga-specific may go
  upstream (relan/exfat) only with Willem's OK.
- **Public repository:** no lab addresses, tokens or private tool names.
  Licence GPL-2.0 or later (`COPYING`).
