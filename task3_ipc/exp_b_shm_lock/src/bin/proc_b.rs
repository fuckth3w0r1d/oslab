use exp_b_shm_lock::{ShmLockGuard, SHM_PATH};
use std::env;
use std::io::{self, Write};
use std::process::{Command, Stdio};
use std::thread;
use std::time::Duration;

fn main() -> io::Result<()> {
    let args: Vec<String> = env::args().collect();
    let pattern = args.get(1).map(|s| s.as_str()).unwrap_or("conf");

    // 1. 等待进程 A 写入 STAGE1 数据
    let ls_data = loop {
        {
            let mut guard = ShmLockGuard::lock(SHM_PATH)?;
            let content = guard.read_message()?;
            if let Some(payload) = content.strip_prefix("STAGE1:\n") {
                break payload.to_string();
            }
        }
        thread::sleep(Duration::from_millis(10));
    };

    // 2. 执行 grep <pattern>
    let mut grep_child = Command::new("grep")
        .arg(pattern)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()?;
    if let Some(mut stdin) = grep_child.stdin.take() {
        let _ = stdin.write_all(ls_data.as_bytes());
    }
    let grep_out = grep_child.wait_with_output()?;
    let grep_text = String::from_utf8_lossy(&grep_out.stdout);
    println!(
        "[Proc B (pid={})] grep \"{}\" 匹配到 {} 行",
        std::process::id(),
        pattern,
        grep_text.lines().count()
    );

    // 3. 执行 wc -l
    let mut wc_child = Command::new("wc")
        .arg("-l")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()?;
    if let Some(mut stdin) = wc_child.stdin.take() {
        let _ = stdin.write_all(grep_text.as_bytes());
    }
    let wc_out = wc_child.wait_with_output()?;
    let wc_text = String::from_utf8_lossy(&wc_out.stdout).trim().to_string();
    println!(
        "[Proc B (pid={})] wc -l 结果 = {}，加锁写回共享内存",
        std::process::id(),
        wc_text
    );

    // 4. 加排他文件锁将最终结果写回 /dev/shm
    {
        let mut guard = ShmLockGuard::lock(SHM_PATH)?;
        guard.write_message(&format!("STAGE3:{}", wc_text))?;
    }

    Ok(())
}
