use std::env;

/// 自定义错误类型，演示枚举 + 模式匹配 + Result 错误处理
#[derive(Debug)]
enum AppError {
    MissingArg,
    InvalidNumber(String),
    OutOfRange(i32),
}

/// 1. 字符串拷贝演示（对比 C 的 strcpy：所有权与安全拷贝，无缓冲区溢出）
fn demo_string_copy() {
    println!("=== 1. 字符串拷贝（对比 C strcpy）===");
    let src = String::from("Hello, Linux from Rust!");
    // 深拷贝，编译器保证内存自动管理与边界安全
    let dst = src.clone();
    // 借用切片，零拷贝且自带长度检查
    let slice: &str = &dst[0..12];
    println!("src   = {src}");
    println!("dst   = {dst}");
    println!("slice = {slice}");
}

/// 2. 使用 Result 解析 argv 并进行条件分支与错误处理
fn parse_positive_limit(args: &[String]) -> Result<i32, AppError> {
    let raw = args.get(1).ok_or(AppError::MissingArg)?;
    let num: i32 = raw
        .parse()
        .map_err(|_| AppError::InvalidNumber(raw.clone()))?;
    if !(1..=100).contains(&num) {
        return Err(AppError::OutOfRange(num));
    }
    Ok(num)
}

/// 3. 安全封装 unsafe 裸指针内存拷贝（对比 C memcpy）
fn safe_copy_bytes(dst: &mut [u8], src: &[u8]) -> Result<usize, &'static str> {
    if dst.len() < src.len() {
        return Err("destination buffer too small");
    }
    // SAFETY:
    // 1. 已检查 dst.len() >= src.len()，不会越界；
    // 2. &mut [u8] 与 &[u8] 在 Rust 借用规则下保证内存区域不重叠。
    unsafe {
        std::ptr::copy_nonoverlapping(src.as_ptr(), dst.as_mut_ptr(), src.len());
    }
    Ok(src.len())
}

fn main() {
    println!("Hello, Linux!");
    demo_string_copy();

    println!("\n=== 2. Result 解析 argv 与条件分支错误处理 ===");
    let args: Vec<String> = env::args().collect();
    match parse_positive_limit(&args) {
        Ok(limit) => println!("解析成功：limit = {limit}（在合法范围 1..=100 内）"),
        Err(AppError::MissingArg) => {
            println!("未提供命令行参数（可尝试运行: cargo run -- 42），使用默认值 10");
        }
        Err(AppError::InvalidNumber(s)) => {
            eprintln!("参数错误：'{s}' 不是合法整数");
        }
        Err(AppError::OutOfRange(n)) => {
            eprintln!("范围错误：{n} 不在 1..=100 内");
        }
    }

    println!("\n=== 3. unsafe 内存拷贝的安全封装 ===");
    let src_bytes = b"OSLab10-Rust";
    let mut dst_bytes = vec![0u8; src_bytes.len()];
    match safe_copy_bytes(&mut dst_bytes, src_bytes) {
        Ok(n) => println!(
            "成功拷贝 {n} 字节: {}",
            String::from_utf8_lossy(&dst_bytes)
        ),
        Err(e) => eprintln!("拷贝失败: {e}"),
    }
}
