# Status

## 2026-12-02

Repository created as **SportsCompiled**. Upstream candidates and reference revisions are pinned. The first target is Wii Sports USA Revision 1 (`RSPE01_01`).

Verified `sys/main.dol` from a local dump against the `ogws` checksum and drafted the WiiCompiled manifest from the executable's boot metadata. The dump stays outside this repository and the extract stays in ignored `work/`. No translation or native build has run yet.

Smartphone Wii Remote support (DSU / Cemuhook, including WiiMoteDSU) waits until the core port is in place.

Next step: build the pinned WiiCompiled CLI and run a first translation pass. See the [port plan](docs/port-plan.md).
