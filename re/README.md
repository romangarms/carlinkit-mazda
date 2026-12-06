# Reverse-engineering helpers

The vendor programs must first be unpacked on the dongle (see `docs/device.md`); copy them from
the stick's `unpacked/` folder. Do not commit them or decompiler output.

- `xref.py BINARY ...`: finds strings and the code that references them in an ARM ELF (needs
  `pyelftools`, `capstone`).
- `ghidra/DumpByStrings.java OUT.c NEEDLE...`: headless Ghidra script; decompiles every function
  that references a string containing a needle, and lists callers.
- `ghidra/DumpByAddr.java OUT.c ADDR...`: decompiles the functions containing the addresses.

      analyzeHeadless proj fake -import unpacked/fakeiOSDevice
      analyzeHeadless proj fake -process -noanalysis -scriptPath re/ghidra \
          -postScript DumpByStrings.java out.c "spspps"

Ghidra shows strings through `DAT_...` literal-pool names, so search the output for those; a
string's literal-pool slots are easy to find by searching the binary for its address.
