# Lab 3: xv6-labs-2026 migration

Validated: 2026-12-08 (Asia/Shanghai).

Upstream: git://g.csail.mit.edu/xv6-labs-2026

Base branch: `syscall`; base commit: `99161db76e00d70945f5248c7439b64323e6077c`.

Previous submitted commit: `28a9a5588844807db9ad7de300864e0e358bf49b`.

## Scope

sandbox mask only; excludes trace, sysinfo, attack and path whitelist. Owner requested preserving existing implemented scope.

## Changes and observations

Renumbered interpose because sync is syscall 22. Restored normal memory initialization, disabled upstream for the excluded attack exercise; initial sbrkmuch failure fixed. Retained previous sandbox CLI.

## Validation

Build succeeded: `make -j2 kernel/kernel fs.img`.

Functional checks:

- `sandbox 0 echo allowed`
- `sandbox 32768 cat README`
- `sandbox 2048 sbtest getpid`
- `sandbox 2 sbtest fork`
- `sandbox 32768 sbtest escape`
- `sandbox 32768 sbtest forkpath`

Full regression: `usertests -q` -> `ALL TESTS PASSED`.

Transcripts and CPU configuration: `validation/`. Expected fault diagnostics in usertests are intentional.

A full `make grade` includes unrelated unfinished exercises and submission metadata; no overall full grade is claimed.

Reproduce with `make CPUS=3 qemu` and the commands above. Use a fresh generated fs.img for independent suites to avoid leftover test files.
