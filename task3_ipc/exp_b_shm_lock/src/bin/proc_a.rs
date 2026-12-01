use exp_b_shm_lock::{ShmLockGuard, SHM_PATH};
use std::env;
use std::io;
use std::process::Command;
use std::thread;
use std::time::Duration;

fn main() -> io::Result<()> {
    let args: Vec<String> = env::args().collect();
    let target_dir = args.get(1).map(|s| s.as_str()).unwrap_or("/etc");

    // 1. 进程 A 执行 ls
    let ls_out = Command::new("ls").arg(target_dir).output()?;
    let ls_text = String::from_utf8_lossy(&ls_out.stdout);
    println!(
        "[Proc A (pid={})] 执行 ls {} 完成，共 {} 行，写入共享内存 {}",
        std::process::id(),
        target_dir,
        ls_text.lines().count(),
        SHM_PATH
    );

    // 2. 加排他文件锁写入 /dev/shm
    {
        let mut guard = ShmLockGuard::lock(SHM_PATH)?;
        guard.write_message(&format!("STAGE1:\n{}", ls_text))?;
    } // 离开作用域自动解锁

    // 3. 轮询等待进程 B 将 grep + wc 结果写回共享内存
    loop {
        {
            let mut guard = ShmLockGuard::lock(SHM_PATH)?;
            let content = guard.read_message()?;
            if let Some(result) = content.strip_prefix("STAGE3:") {
                println!(
                    "[Proc A (pid={})] 从共享内存收到最终 wc -l 结果: {}",
                    std::process::id(),
                    result.trim()
                );
                break;
            }
        }
        thread::sleep(Duration::from_millis(10));
    }

    // 清理共享内存文件
    let _ = std::fs::remove_file(SHM_PATH);
    Ok(())
}
