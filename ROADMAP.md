# ROADMAP.md: exfat

The progress tracker for exfat-handler. Keep it current.

## Status

- exfat-handler 1.15 (2026-12-29): writing to a file opened with
  `MODE_OLDFILE` works (was error 214). Tested as a trial on DEV, last in the
  night test on ApolloOS R9.9.19-beta (47 appends, 0 refused, 0 wrong bytes).
  Not in an EXP yet.
- exfat-handler 1.11 (2026-09-16). Joined Apollo Projects on 2026-12-12.

## Open decisions (Willem; moved from AGENTS.md)

1. **Enabling writes.** Controlled by `make WRITE=1`, which sets
   `EXFAT_AMIGA_ALLOW_WRITE`. Default is 0 and compiles the write path
   out. Read-write builds are for **scratch media only** until each phase
   is proven; see `amiga/README.md`, "Write bring-up".
2. **`mkfs` / `fsck` equivalents** - in scope or not.
3. **Protection bits and comments.** Currently every object reports
   `FIBF_WRITE | FIBF_DELETE` set (read-only) plus `FIBF_ARCHIVE` from the
   exFAT attribute. exFAT has nowhere to keep an AmigaDOS comment.
4. **Testing.** Real V4 hardware only, or is there an emulator path? A
   host-side build of the format logic for unit testing is still
   advisable.

## Open items

- [ ] 1.14: the ROM tag prints its `[exfat romtag]` lines only in a debug
      build; a normal build is silent on serial (Willem, 2026-12-24). Build it,
      test it from the EXP ROM on a V4, then release it.
- [ ] Fill in AGENTS.md's `not set yet` fields (target core, models).
- [ ] Revisit the provisional write-phase choices before general use
      (AGENTS.md: flush policy, VolumeDirty, comments, read-only
      fallback).
- [ ] Merge the 3 new upstream commits from `relan/exfat` master.
- [ ] **Target exception (Willem):** proposed text for the hub
      instructions: "Exception, exfat: a fork of relan/exfat; amiga/ is V4
      68k code, the rest is upstream's portable C (FUSE and utilities for
      Linux, macOS, FreeBSD) and keeps building there."

## Decisions

- ROM residency: dismissed once, then resolved by 2026-09-11 (AGENTS.md
  has the record); exFAT ROMs do not need fat95.
- 1.6: inhibit/uninhibit is the card-swap mechanism (with sagasd.device
  2.38+).
- 2026-12-12: joined Apollo Projects; one main repo, no satellites.
