# MEMORY.md: exfat working facts

Facts that change; rules are in CLAUDE.md and AGENTS.md, plans in
ROADMAP.md. Started 2026-12-12 at the import into Apollo Projects. The
repo had `CLAUDE.md` = `@AGENTS.md`; there was no old local Claude
memory for it.

## State (2026-12-12)

- Latest version **exfat-handler 1.11** (2026-09-16, verified on hardware
  2026-09-17): byte-wise free count, one-read VBR checksum, power-of-two
  divide. 1.10 cut the DEBUG=0 handler from 59,128 to 47,644 bytes.
- 2026-11-07: builds against ApolloCrossDev (NDK 3.2, ApolloLib there);
  AKB submodule added.
- Fork state: 27 commits ahead of `relan/exfat` master, 3 behind.
- ROM + `WRITE=1` verified 2026-09-11 (exfat-handler 1.4 from Kickstart,
  read-write card mounted by sagasd.device, CD32 title Brian the Lion).
