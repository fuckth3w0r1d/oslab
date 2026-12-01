use std::collections::VecDeque;
use std::sync::{Arc, Condvar, Mutex};
use std::thread;
use std::time::Duration;

/// 计数信号量 = Mutex + Condvar（实现经典 P/V 原语）
struct Sem {
    count: Mutex<usize>,
    cv: Condvar,
}

impl Sem {
    fn new(init: usize) -> Self {
        Self {
            count: Mutex::new(init),
            cv: Condvar::new(),
        }
    }

    /// P 操作：计数为 0 时阻塞等待，否则减 1
    fn wait(&self) {
        let mut c = self.count.lock().unwrap();
        while *c == 0 {
            c = self.cv.wait(c).unwrap();
        }
        *c -= 1;
    }

    /// V 操作：计数加 1 并唤醒一个等待线程
    fn post(&self) {
        let mut c = self.count.lock().unwrap();
        *c += 1;
        self.cv.notify_one();
    }
}

/// 经典生产者-消费者模型：两个计数信号量 (empty, full) + 一把互斥锁 (buffer)
struct BoundedBuffer<T> {
    buffer: Mutex<VecDeque<T>>,
    empty: Sem, // 空槽位数，初值 = capacity
    full: Sem,  // 已占用槽位数，初值 = 0
    capacity: usize,
}

impl<T> BoundedBuffer<T> {
    fn new(capacity: usize) -> Self {
        Self {
            buffer: Mutex::new(VecDeque::with_capacity(capacity)),
            empty: Sem::new(capacity),
            full: Sem::new(0),
            capacity,
        }
    }

    fn produce(&self, item: T) -> usize {
        self.empty.wait(); // P(empty)：等待空位
        let len = {
            let mut buf = self.buffer.lock().unwrap(); // 互斥访问缓冲区
            assert!(buf.len() < self.capacity, "buffer overflow!");
            buf.push_back(item);
            buf.len()
        }; // MutexGuard 在此 drop，自动解锁
        self.full.post(); // V(full)：通知消费者有新数据
        len
    }

    fn consume(&self) -> (T, usize) {
        self.full.wait(); // P(full)：等待有数据
        let (item, len) = {
            let mut buf = self.buffer.lock().unwrap(); // 互斥访问缓冲区
            let item = buf.pop_front().expect("buffer underflow!");
            (item, buf.len())
        };
        self.empty.post(); // V(empty)：通知生产者有空位
        (item, len)
    }
}

fn main() {
    const CAPACITY: usize = 4;
    const NUM_PRODUCERS: usize = 2;
    const ITEMS_PER_PRODUCER: usize = 6; // 总共 12 个产品
    const NUM_CONSUMERS: usize = 3;
    const ITEMS_PER_CONSUMER: usize = 4; // 总共消费 12 个产品

    println!(
        "=== 经典同步互斥模型：生产者-消费者（容量={CAPACITY}, 生产者={NUM_PRODUCERS}, 消费者={NUM_CONSUMERS}）==="
    );

    let queue = Arc::new(BoundedBuffer::<(usize, usize)>::new(CAPACITY));
    let total_consumed = Arc::new(Mutex::new(0usize));
    let mut handles = Vec::new();

    // 启动生产者线程
    for pid in 0..NUM_PRODUCERS {
        let q = Arc::clone(&queue);
        handles.push(thread::spawn(move || {
            for seq in 1..=ITEMS_PER_PRODUCER {
                let len = q.produce((pid, seq));
                println!("[生产者 {pid}] 生产产品 ({pid}, {seq}) -> 缓冲区长度: {len}/{CAPACITY}");
                thread::sleep(Duration::from_millis(20));
            }
        }));
    }

    // 启动消费者线程
    for cid in 0..NUM_CONSUMERS {
        let q = Arc::clone(&queue);
        let cnt = Arc::clone(&total_consumed);
        handles.push(thread::spawn(move || {
            for _ in 0..ITEMS_PER_CONSUMER {
                let ((pid, seq), len) = q.consume();
                println!("  [消费者 {cid}] 消费产品 ({pid}, {seq}) -> 缓冲区剩余: {len}/{CAPACITY}");
                *cnt.lock().unwrap() += 1;
                thread::sleep(Duration::from_millis(35));
            }
        }));
    }

    for h in handles {
        h.join().unwrap();
    }

    let consumed = *total_consumed.lock().unwrap();
    let remaining = queue.buffer.lock().unwrap().len();
    println!(
        "\n=== 验证结果 ===\n总生产数: {}, 总消费数: {}, 缓冲区剩余: {}",
        NUM_PRODUCERS * ITEMS_PER_PRODUCER,
        consumed,
        remaining
    );
    assert_eq!(consumed, NUM_PRODUCERS * ITEMS_PER_PRODUCER);
    assert_eq!(remaining, 0);
}
