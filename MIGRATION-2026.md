# Lab 1: xv6-labs-2026 migration

Validated: 2026-12-08 (Asia/Shanghai).

Upstream: git://g.csail.mit.edu/xv6-labs-2026

Base branch: `util`; base commit: `8138d07d83441198b898e37d22840f5900cc0c32`.

Previous submitted commit: `a6b6ea50b6bdbb351e230754a59bf6e6f49232aa`.

## Scope

stdin/stdout copy (task1). Owner requested preserving existing implemented scope.

## Changes and observations

Preserved existing copy program.

## Validation

Build succeeded: `make -j2 kernel/kernel fs.img`.

Functional checks:

- `echo MIGRATION_COPY | task1`
- `echo redirection > src1`
- `task1 < src1 > dst1`
- `cat dst1`
- `task1 < README > copyreadme`
- `wc README copyreadme`

Full regression: `usertests -q` -> `ALL TESTS PASSED`.

Transcripts and CPU configuration: `validation/`. Expected fault diagnostics in usertests are intentional.

A full `make grade` includes unrelated unfinished exercises and submission metadata; no overall full grade is claimed.

Reproduce with `make CPUS=3 qemu` and the commands above. Use a fresh generated fs.img for independent suites to avoid leftover test files.
