# Lab 9: xv6-labs-2026 migration

Validated: 2026-12-08 (Asia/Shanghai).

Upstream: git://g.csail.mit.edu/xv6-labs-2026

Base branch: `fs`; base commit: `cf6d1809e6d2a39699df0a6cceb75ce962dd4cd0`.

Previous submitted commit: `ef0162e063de2c728abde7f39672267d13c0a2c3`.

## Scope

symlinks and ln -s only; excludes large-file extension. Owner requested preserving existing implemented scope.

## Changes and observations

Kept 2026 parent/link-count checks in create; renumbered syscall. Initial nonstandard 3-CPU regression failed reparent. Official fs configuration (1 CPU) passed focused reparent and full regression; scheduler untouched.

## Validation

Build succeeded: `make -j2 kernel/kernel fs.img`.

Functional checks:

- `symlinktest`
- `echo linkdata > target`
- `ln -s /target /shortcut`
- `cat shortcut`
- `rm target`
- `cat shortcut`
- `echo replaced > target`
- `cat shortcut`

Full regression: `usertests -q` -> `ALL TESTS PASSED`.

Transcripts and CPU configuration: `validation/`. Expected fault diagnostics in usertests are intentional.

A full `make grade` includes unrelated unfinished exercises and submission metadata; no overall full grade is claimed.

Reproduce with `make CPUS=1 qemu` and the commands above. Use a fresh generated fs.img for independent suites to avoid leftover test files.
