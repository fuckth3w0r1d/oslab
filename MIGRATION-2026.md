# Lab 7: xv6-labs-2026 migration

Validated: 2026-12-08 (Asia/Shanghai).

Upstream: git://g.csail.mit.edu/xv6-labs-2026

Base branch: `lock`; base commit: `5e4dc762463481d1834b897cb8f13cb75f4cd81b`.

Previous submitted commit: `ba472801a50acb6a6ad0842bc1a42b8520836b7f`.

## Scope

rwspinlock and ticks only; excludes per-CPU allocator. Owner requested preserving existing implemented scope.

## Changes and observations

Original 2026 rwlock test unchanged; 4 CPUs. ticks waits now use sleep_prepare/read_release/sleep/read_acquire instead of old sleep_read.

## Validation

Build succeeded: `make -j2 kernel/kernel fs.img`.

Functional checks:

- `rwlktest`

Full regression: `usertests -q` -> `ALL TESTS PASSED`.

Transcripts and CPU configuration: `validation/`. Expected fault diagnostics in usertests are intentional.

A full `make grade` includes unrelated unfinished exercises and submission metadata; no overall full grade is claimed.

Reproduce with `make CPUS=4 qemu` and the commands above. Use a fresh generated fs.img for independent suites to avoid leftover test files.
