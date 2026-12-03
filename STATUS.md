# Status

## 2026-12-02

Repository created as **SportsCompiled**. Upstream candidates and reference revisions are pinned. The first target is Wii Sports USA Revision 1 (`RSPE01_01`).

Verified `sys/main.dol` from a local dump against the `ogws` checksum. The pinned WiiCompiled CLI built without changes on .NET 10. The strict entry-point-only translation emitted 2,224 functions; adding the revision's `ogws` symbols raised that to 14,161. The translator emitted a runtime configuration, a data initializer, and a 72-shard CMake graph without Mario Kart Wii runtime hooks.

The dump stays outside this repository; game-derived C++ and data stay in ignored `work/`. The native port has not been compiled or run.

Smartphone Wii Remote support (DSU / Cemuhook, including WiiMoteDSU) waits until the core port is in place.

Next step: build a minimal native startup harness and exercise the recompiled entry point. See the [port plan](docs/port-plan.md).
