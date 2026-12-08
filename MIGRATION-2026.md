# Lab 5: xv6-labs-2026 migration

Validated: 2026-12-08 (Asia/Shanghai).

Upstream: git://g.csail.mit.edu/xv6-labs-2026

Base branch: `traps`; base commit: `cdb46aaccca2b22dc7422667f186969d3b31b1fc`.

Previous submitted commit: `e8208f99d5909a21f250a1c9f7c2e204c28885cf`.

## Scope

call assembly demonstrations only; excludes backtrace/alarm. Owner requested preserving existing implemented scope.

## Changes and observations

Missing printf argument is retained only as an intentional undefined-behavior demonstration. No expected y value is asserted.

## Validation

Build succeeded: `make -j2 kernel/kernel fs.img`.

Functional checks:

- `call`

Full regression: `usertests -q` -> `ALL TESTS PASSED`.

Transcripts and CPU configuration: `validation/`. Expected fault diagnostics in usertests are intentional.

A full `make grade` includes unrelated unfinished exercises and submission metadata; no overall full grade is claimed.

Reproduce with `make CPUS=3 qemu` and the commands above. Use a fresh generated fs.img for independent suites to avoid leftover test files.
