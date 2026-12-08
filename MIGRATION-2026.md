# Lab 6: xv6-labs-2026 migration

Validated: 2026-12-08 (Asia/Shanghai).

Upstream: git://g.csail.mit.edu/xv6-labs-2026

Base branch: `cow`; base commit: `04d468d0726182082437dd957626f292d51dbaf4`.

Previous submitted commit: `30e4369da8dcc393f57554184355e45e4e6baed7`.

## Scope

COW fork. Owner requested preserving existing implemented scope.

## Changes and observations

Adapted to psz parameters and retained new lazy copyin/copyinstr behavior; copyout resolves COW before writing.

## Validation

Build succeeded: `make -j2 kernel/kernel fs.img`.

Functional checks:

- `cowtest`

Full regression: `usertests -q` -> `ALL TESTS PASSED`.

Transcripts and CPU configuration: `validation/`. Expected fault diagnostics in usertests are intentional.

A full `make grade` includes unrelated unfinished exercises and submission metadata; no overall full grade is claimed.

Reproduce with `make CPUS=3 qemu` and the commands above. Use a fresh generated fs.img for independent suites to avoid leftover test files.
