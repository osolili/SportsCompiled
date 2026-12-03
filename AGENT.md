# Project notes

- Build a native PC port of Wii Sports using static recompilation. Target
  USA Revision 1 first.
- Refer to [the port plan](docs/port-plan.md) and [current status](STATUS.md)
  before starting a new milestone.
- Keep upstream trees separate and use the pins in `deps.lock`. Keep local
  extracts and generated output in `work/`; no game code or assets belong
  in the repository.
- After core gameplay works, add Wii Remote input from phones on the LAN,
  compatible with DSU / Cemuhook apps such as WiiMoteDSU.
