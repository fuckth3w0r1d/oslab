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
    fn wait(&self, wait_msg: &str) {
        let mut c = self.count.lock().unwrap();
        while *c == 0 {
            println!("{wait_msg}");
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

impl<T: std::fmt::Debug> BoundedBuffer<T> {
    fn new(capacity: usize) -> Self {
        Self {
            buffer: Mutex::new(VecDeque::with_capacity(capacity)),
            empty: Sem::new(capacity),
            full: Sem::new(0),
            capacity,
        }
    }

    fn produce(&self, producer_id: usize, item: T) {
        self.empty.wait(&format!(
            "[生产者 {producer_id}] 缓冲区已满 ({0}/{0})，P(empty) 阻塞等待空位...",
            self.capacity
        )); // P(empty)：等待空位
        {
            let mut buf = self.buffer.lock().unwrap(); // 互斥访问缓冲区
            assert!(buf.len() < self.capacity, "buffer overflow!");
            let label = format!("{item:?}");
            buf.push_back(item);
            // 在持锁临界区内打印日志，保证输出顺序与真实操作顺序严格一致
            println!(
                "[生产者 {producer_id}] 生产产品 {label} -> 缓冲区长度: {}/{}",
                buf.len(),
                self.capacity
            );
        } // MutexGuard 在此 drop，自动解锁
        self.full.post(); // V(full)：通知消费者有新数据
    }

    fn consume(&self, consumer_id: usize) -> T {
        self.full.wait(&format!(
            "  [消费者 {consumer_id}] 缓冲区已空 (0/{})，P(full) 阻塞等待数据...",
            self.capacity
        )); // P(full)：等待有数据
        let item = {
            let mut buf = self.buffer.lock().unwrap(); // 互斥访问缓冲区
            let item = buf.pop_front().expect("buffer underflow!");
            println!(
                "  [消费者 {consumer_id}] 消费产品 {item:?} -> 缓冲区剩余: {}/{}",
                buf.len(),
                self.capacity
            );
            item
        };
        self.empty.post(); // V(empty)：通知生产者有空位
        item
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

    // 启动生产者线程（生产较快，必然先填满 4/4 并触发 P(empty) 阻塞）
    for pid in 0..NUM_PRODUCERS {
        let q = Arc::clone(&queue);
        handles.push(thread::spawn(move || {
            for seq in 1..=ITEMS_PER_PRODUCER {
                q.produce(pid, (pid, seq));
                thread::sleep(Duration::from_millis(10));
            }
        }));
    }

    // 启动消费者线程（先短暂延迟，让生产者先填满缓冲区，再慢速消费）
    for cid in 0..NUM_CONSUMERS {
        let q = Arc::clone(&queue);
        let cnt = Arc::clone(&total_consumed);
        handles.push(thread::spawn(move || {
            thread::sleep(Duration::from_millis(80));
            for _ in 0..ITEMS_PER_CONSUMER {
                let _item = q.consume(cid);
                *cnt.lock().unwrap() += 1;
                thread::sleep(Duration::from_millis(60));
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
