use std::fs::{File, OpenOptions};
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::os::unix::io::AsRawFd;

pub const SHM_PATH: &str = "/dev/shm/oslab10_ipc_demo";

// Linux flock(2) 常量
const LOCK_EX: i32 = 2;
const LOCK_UN: i32 = 8;

extern "C" {
    fn flock(fd: i32, operation: i32) -> i32;
}

/// 基于 RAII 的文件排他锁守卫：创建时加 LOCK_EX，离开作用域 Drop 时自动 LOCK_UN
pub struct ShmLockGuard {
    file: File,
}

impl ShmLockGuard {
    pub fn lock(path: &str) -> io::Result<Self> {
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .open(path)?;
        let ret = unsafe { flock(file.as_raw_fd(), LOCK_EX) };
        if ret != 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(Self { file })
    }

    pub fn write_message(&mut self, msg: &str) -> io::Result<()> {
        self.file.set_len(0)?;
        self.file.seek(SeekFrom::Start(0))?;
        self.file.write_all(msg.as_bytes())?;
        self.file.flush()?;
        Ok(())
    }

    pub fn read_message(&mut self) -> io::Result<String> {
        self.file.seek(SeekFrom::Start(0))?;
        let mut buf = String::new();
        self.file.read_to_string(&mut buf)?;
        Ok(buf)
    }
}

impl Drop for ShmLockGuard {
    fn drop(&mut self) {
        unsafe {
            flock(self.file.as_raw_fd(), LOCK_UN);
        }
    }
}
