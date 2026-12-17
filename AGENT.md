# Project notes

- Build a native PC port of Wii Sports using static recompilation. Target
  USA Revision 1 first.
- Refer to [the port plan](docs/port-plan.md) and [current status](STATUS.md)
  before starting a new milestone.
- Keep upstream trees separate and use the pins in `deps.lock`. Keep local
  extracts and generated output in `work/`; no game code or assets belong
  in the repository.
- Target playable frame rates on 64-bit Raspberry Pi 4 with physical Wii
  Remotes and a powered IR bar. Measure the real hardware separately from
  desktop and emulated runs.
- Recover editable C++ Tennis routines for the companion six-player mod.
  Keep stock doubles available and compare changed rules with the original.
