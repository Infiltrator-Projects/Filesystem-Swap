# Swap Common V2 migration

All on-disk interpretation and mutation live in the hosted shared object. The private worker and its duplicate header and bitmap parsers have been retired. The POSIX summary reader uses the installed interface's inspect and map operations. Operating-system activity counters come from the host.

The original 4 KiB v1 interface remains available. The current format catalogue adds the other native page sizes and producer layouts. Size-negotiated volume operations expose physical allocation, label and UUID changes, resize, bad-page retirement, trim, checks and recovery. Media operations recognise hibernation identities and require a durable exclusive host for changes.

The provider receives UUID entropy from its Common V2 host. The revised paths await the organisation-wide testing and release phase. The earlier qualification record covers the source revision named in that evidence.

[Engineering reference](docs/Swap-TECHNICAL-REFERENCE.md) · [Original migration revision](https://github.com/Infiltrator-Projects/Filesystem-Swap/tree/74ea959c903c)
