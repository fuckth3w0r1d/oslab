# Lab 4: xv6-labs-2026 migration

Validated: 2026-12-08 (Asia/Shanghai).

Upstream: git://g.csail.mit.edu/xv6-labs-2026

Base branch: `pgtbl`; base commit: `d1eb62f6339ae811083a0c2f24fc496f8390fd9d`.

Previous submitted commit: `bfde7d0e09af7a2e9238902282284eb16a68690f`.

## Scope

kernel superpages only; excludes user superpages and other pgtbl tasks. Owner requested preserving existing implemented scope.

## Changes and observations

Ported mixed kernel mappings and validation. Retained new VM APIs; use printk; renumbered validation syscall.

## Validation

Build succeeded: `make -j2 kernel/kernel fs.img`.

Functional checks:

- `ksupertest`

Full regression: `usertests -q` -> `ALL TESTS PASSED`.

Transcripts and CPU configuration: `validation/`. Expected fault diagnostics in usertests are intentional.

A full `make grade` includes unrelated unfinished exercises and submission metadata; no overall full grade is claimed.

Reproduce with `make CPUS=3 qemu` and the commands above. Use a fresh generated fs.img for independent suites to avoid leftover test files.
