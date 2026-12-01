use std::env;
use std::io::{self, Read, Write};
use std::process::{Command, Stdio};
use std::thread;

fn main() -> io::Result<()> {
    let args: Vec<String> = env::args().collect();
    let target_dir = args.get(1).map(|s| s.as_str()).unwrap_or("/etc");
    let pattern = args.get(2).map(|s| s.as_str()).unwrap_or("conf");

    println!("=== 实验 A：三进程管道链 ls {} | grep {} | wc -l ===", target_dir, pattern);

    // 阶段 1：启动进程 A (ls)
    let mut ls_child = Command::new("ls")
        .arg(target_dir)
        .stdout(Stdio::piped())
        .spawn()?;

    // 阶段 2：启动进程 B (grep)
    let mut grep_child = Command::new("grep")
        .arg(pattern)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()?;

    // 阶段 3：启动进程 C (wc -l)
    let mut wc_child = Command::new("wc")
        .arg("-l")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()?;

    // 线程 1：从 ls 管道读取，记录阶段 1 结果并转发给 grep 的 stdin
    let mut ls_stdout = ls_child.stdout.take().expect("ls stdout");
    let mut grep_stdin = grep_child.stdin.take().expect("grep stdin");
    let t_ls_to_grep = thread::spawn(move || -> io::Result<String> {
        let mut buf = Vec::new();
        ls_stdout.read_to_end(&mut buf)?;
        // 写入 grep stdin，忽略可能的 BrokenPipe（如 grep 提前退出）
        let _ = grep_stdin.write_all(&buf);
        drop(grep_stdin); // 关闭写端，通知 grep EOF
        Ok(String::from_utf8_lossy(&buf).into_owned())
    });

    // 线程 2：从 grep 管道读取，记录阶段 2 结果并转发给 wc 的 stdin
    let mut grep_stdout = grep_child.stdout.take().expect("grep stdout");
    let mut wc_stdin = wc_child.stdin.take().expect("wc stdin");
    let t_grep_to_wc = thread::spawn(move || -> io::Result<String> {
        let mut buf = Vec::new();
        grep_stdout.read_to_end(&mut buf)?;
        let _ = wc_stdin.write_all(&buf);
        drop(wc_stdin); // 关闭写端，通知 wc EOF
        Ok(String::from_utf8_lossy(&buf).into_owned())
    });

    // 主进程 A 接收进程 C (wc -l) 的最终输出
    let mut wc_output = String::new();
    wc_child
        .stdout
        .take()
        .expect("wc stdout")
        .read_to_string(&mut wc_output)?;

    // 等待转发线程结束并获取各阶段输出
    let ls_out = t_ls_to_grep.join().expect("thread 1 panicked")?;
    let grep_out = t_grep_to_wc.join().expect("thread 2 panicked")?;

    // 必须 wait 全部子进程，防止产生 Z 状态僵尸进程
    let ls_status = ls_child.wait()?;
    let grep_status = grep_child.wait()?;
    let wc_status = wc_child.wait()?;

    println!("[阶段 1: ls] 共 {} 行（前 5 项预览）:", ls_out.lines().count());
    for line in ls_out.lines().take(5) {
        println!("  {line}");
    }

    println!("\n[阶段 2: grep \"{}\"] 共 {} 行（前 5 项预览）:", pattern, grep_out.lines().count());
    for line in grep_out.lines().take(5) {
        println!("  {line}");
    }

    println!("\n[阶段 3: wc -l 返回给主进程 A] 行数 = {}", wc_output.trim());
    println!(
        "[子进程回收状态] ls={}, grep={}, wc={}",
        ls_status, grep_status, wc_status
    );

    Ok(())
}
