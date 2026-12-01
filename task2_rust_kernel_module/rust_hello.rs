// SPDX-License-Identifier: GPL-2.0

//! A minimal Rust Linux kernel module for OS Lab 10.

use kernel::prelude::*;

module! {
    type: HelloModule,
    name: "rust_hello",
    authors: ["OS Course"],
    description: "A minimal Rust kernel module for OS Lab 10",
    license: "GPL",
}

struct HelloModule {
    magic: u32,
}

fn check_platform() -> Result<u32> {
    Ok(0xCAFE)
}

impl kernel::Module for HelloModule {
    fn init(_module: &'static ThisModule) -> Result<Self> {
        let magic = check_platform()?;
        pr_info!("Hello from Rust! loaded, magic = {:#x}\n", magic);
        Ok(HelloModule { magic })
    }
}

impl Drop for HelloModule {
    fn drop(&mut self) {
        pr_info!("Goodbye, Linux! (from Rust) unloaded, magic = {:#x}\n", self.magic);
    }
}
