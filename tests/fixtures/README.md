# Linux v0 interoperability fixture

> **Historical v0 fixture.** This fixture is retained as provenance and for the pending extraction to Filesystem-Swap0; it must not be used as evidence of Swap1 format compatibility.

The 4,096-byte header was produced on a 1,048,576-byte zero-filled file with the Debian Etch amd64 binary `/sbin/mkswap -v0 -p 4096` from util-linux 2.12r-19etch1. The unmodified header contains both available and unavailable slots. The last set bit is 223. To reproduce the image, append zero bytes up to the stated image length.

The Debian package SHA-256 is `6d1f03bf533a64328bdc11b6021bdf07a3bab5a0bb502231201570aee24331e1`. The header SHA-256 is `b853daa9aba3e9fb71bdfaa6fd568d41bc327d3bd9eeb40053593a11bae2ce81`.

[Debian archive package](https://archive.debian.org/debian/pool/main/u/util-linux/util-linux_2.12r-19etch1_amd64.deb)
