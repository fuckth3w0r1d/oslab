# Lab 2: xv6-labs-2026 migration

Validated: 2026-12-08 (Asia/Shanghai).

Upstream: git://g.csail.mit.edu/xv6-labs-2026

Base branch: `util`; base commit: `8138d07d83441198b898e37d22840f5900cc0c32`.

Previous submitted commit: `07c95e9d8edb621b752bf1d8137c6a8d5cb40a29`.

## Scope

sleep, primes, sixfive, recursive find and exec. Owner requested preserving existing implemented scope.

## Changes and observations

Fixed stdin/multiple-file input, leading-zero numeric output, directory matching and multi-argument exec. All 15 relevant official util tests pass. Initial regression was contaminated by /a left by grade fixtures; clean-image rerun passed.

## Validation

Build succeeded: `make -j2 kernel/kernel fs.img`.

Functional checks:

- `sleep 0`
- `sleep 2`
- `sleep z`
- `primes`
- `sixfive sixfives.txt`
- `mkdir ftest`
- `echo needle > ftest/needle`
- `find . needle`
- `find . needle -exec cat`

Full regression: `usertests -q` -> `ALL TESTS PASSED`.

Transcripts and CPU configuration: `validation/`. Expected fault diagnostics in usertests are intentional.

A full `make grade` includes unrelated unfinished exercises and submission metadata; no overall full grade is claimed.

Reproduce with `make CPUS=3 qemu` and the commands above. Use a fresh generated fs.img for independent suites to avoid leftover test files.
