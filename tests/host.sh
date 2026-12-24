#!/bin/bash
set -euo pipefail
m=kernel/rustnet
cargo test --offline --manifest-path "$m/Cargo.toml"
cargo build --offline --manifest-path "$m/Cargo.toml"
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -O2 -no-pie tests/mock_net.c "$m/target/debug/librustnet.a" -ldl -lpthread -lm -o "$tmp"
"$tmp"
