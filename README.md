# xv6 期末实验 · 多核调度

以小组集成版 `labfinal-r3t2` 的 `fd67d60` 为起点。任务一沿用多核 MLFQ，任务三实现 RT、FAIR 和 Idle 三种调度类。两个内核共用进程创建、唤醒、上下文切换、退出和统计代码。`SCHED` 只决定链接哪一套调度策略。

## 编译和演示

测试环境为 Ubuntu 24.04.5 LTS、RISC-V GCC 13.3.0、QEMU 8.2.2。需安装 GNU Make、GCC、RISC-V 交叉工具链、QEMU RISC-V、Perl、bc 和 Python 3。已有实验环境可直接在源码目录运行。首次安装可使用以下命令。

```sh
sudo apt install build-essential gcc-riscv64-linux-gnu binutils-riscv64-linux-gnu qemu-system-misc perl bc python3
```

在 Ubuntu 终端按下列顺序启动，每次退出 QEMU 都按 `Ctrl+A`，松开后按 `X`。第二列中的命令在 xv6 的 `$` 提示符后逐条输入。

| Ubuntu 命令 | xv6 命令 | 现场观察 |
|---|---|---|
| `make qemu SCHED=CLASS CPUS=1` | `classtest`、`schedbench`、`schedbench wake` | 强制竞争同一核，验证抢占、轮转和分配比例，测量就绪等待 |
| `make qemu SCHED=CLASS CPUS=4` | `classtest`、`schedstat`、`schedstat rt 1`、`schedstat fair 2048` | 验证四核同时工作，查看四个独立的 Idle 任务及指定策略的进程 |
| `make qemu SCHED=MLFQ CPUS=1` | `schedbench`、`schedbench wake` | 取得原调度算法的单核对照数据 |
| `make qemu SCHED=MLFQ CPUS=4` | `ostest all`、`schedtest preempt`、`schedtest feedback`、`schedtest aging` | 复现集成系统及多级反馈队列 |

默认配置为 `CLASS`、4 个 CPU、256 MiB 内存。启动时的 `scheduler` 一行会显示实际策略。切换模式会自动重新链接。`make qemu` 会创建新的文件系统镜像，需要继续使用已有镜像时执行 `make qemu-fs`。从其他分支切换过来，建议首次执行 `make clean`。

## 自动验证

```sh
make test-sched SCHED=CLASS
make test-sched SCHED=MLFQ
make test SCHED=CLASS CPUS=4
make test SCHED=MLFQ CPUS=4
```

`test-sched` 只运行调度及查询用例。`test` 还会运行集成回归，包括写满 65,803 个数据块的 `bigfile` 和 `usertests -q`，这两项需要较长时间。各用例独立启动 QEMU，磁盘使用快照。`class-single`、`schedbench` 固定 1 核，`class-smp`、`rwlktest`、`schedtest-aging` 固定 4 核。其余用例使用 `CPUS`。单独复查某个用例时，先构建所需内核，再请求用例名。

```sh
make SCHED=CLASS
python3 tests/run.py class-single class-smp
make SCHED=MLFQ
python3 tests/run.py schedtest-preempt schedtest-feedback schedtest-aging
```

## 调度决策和锁

- `kernel/proc.c` 执行 `sched_pick`、进程锁交接和 `swtch`。创建、唤醒和从睡眠中终止进程时统一由 `sched_ready` 入队。调度器在进程切回后通过 `sched_finish` 结账，只有 `RUNNABLE` 进程重新入队。
- `kernel/sched_mlfq.c` 保留每核 4 级队列、工作窃取、阻塞反馈和每 50 tick 的老化提升。0 级最高，时间片依次为 2、4、8、16 tick。
- `kernel/sched.c` 按 `rt_sched_class`、`fair_sched_class`、`idle_sched_class` 的顺序选取进程。多核共用就绪队列。进程先持有 `p->lock` 再请求队列锁。挑选进程时在队列锁内摘链，释放队列锁后才获取进程锁。各 CPU 不会重复选择同一节点，切换上下文时不携带队列锁。
- `kernel/sched_rt.c` 为 0 至 3 级实时优先级各维护 FIFO。高优先级入队时给正在运行低优先级任务的 CPU 设置重新调度标志，同优先级每 2 tick 轮转。`kernel/trap.c` 在安全的中断或系统调用返回处让出 CPU。跨核没有额外发送 IPI，响应可能等到目标核下次时钟中断。持续满载的高优先级实时进程可能使普通任务长期等待。
- `kernel/sched_fair.c` 实现教学版 CFS。`kernel/sched_stats.c` 使用 `r_time()` 差值结算 CPU 时间，虚拟时间增量约为 `实际运行增量 × 1024 / weight`。按虚拟时间递增插入链表，相同时先入先出。新进程和唤醒进程使用单调的 `min_vruntime` 下界。最多 128 个进程，链表插入开销为 O(n)，取队首为 O(1)。
- `kernel/sched_idle.c` 为每个 CPU 保留独立的内核栈、上下文和计数器。仅在没有可运行任务时切入该核的 Idle 执行 `wfi`。Idle 不占用普通进程表，没有用户页表和可被 `kill` 的正 PID。

## 用户接口

程序包含 `kernel/types.h`、`kernel/schedinfo.h` 和 `user/user.h`。调度器接口的系统调用号为 46 至 48。

| 接口 | 语义 |
|---|---|
| `setsched(policy, param)` | 只改变当前进程。CLASS 支持 `SCHED_RT` 的 0 至 3 级和 `SCHED_FAIR` 的 128 至 4096 权重。MLFQ 只接受 `SCHED_MLFQ`。成功为 0，参数无效为 -1。 |
| `getsched(pid, &info)` | PID 0 查询自己。正数查询存在的进程，包括尚未被回收的僵尸进程。 |
| `schedlist(rows, capacity)` | 返回实际填入行数。容量上限为 `NPROC + NCPU`，包含在线 CPU 的 Idle 信息。各行独立采样，大数组放在全局区或堆上。 |

新建进程在 CLASS 下默认进入 FAIR，权重为 1024。`fork` 不继承实时权限，`exec` 保留本进程策略。`setpriority` 在 MLFQ 中设置队列层，CLASS 中普通进程的 0 到 3 级映射为 1024、512、256、128 的权重，RT 进程则调整实时优先级。

## 读懂测试结果

`classtest` 在单核上用管道唤醒被阻塞的高优先级进程。控制进程检查唤醒延迟，还会在持续运行的 4 tick 内确认低优先级进程的 CPU 计时及获选次数保持不变。同级轮转检查 16 tick 内双方的运行增量和调度次数。公平性检查分别使用 1∶1 与 1∶2 权重，目标份额允许偏差 6 个百分点。四核用例启动 8 个工作进程，要求每个进程均前进并覆盖全部在线 CPU。定期采样的 CPU 编号变化只反映观察到的迁移。

`schedstat` 的 RUN、VRUN、WAIT 单位为千分之一 tick，分别表示 CPU 运行时间、虚拟运行时间和就绪等待时间。PICKS 是获选次数，包含同一进程被再次选中。`schedstat rt 1` 和 `schedstat fair 2048` 只修改查询工具自身，退出后 shell 的策略保持不变。

`schedbench [每轮tick数]` 默认 60 tick，取值 12 至 1200。三个进程通过管道同步，采用同一截止时刻。SHARE 以三个进程的运行增量之和为分母。MLFQ 两轮均采用默认策略，权重参数仅在 CLASS 生效。`schedbench wake` 在单核下使用高、低优先级各一个进程，收集 8 次唤醒的就绪等待增量，输出平均值和最大值。其单位是 RISC-V 时间计数，名义上 1,000,000 个计数为一个 tick。QEMU 的宿主机负载会影响测量值。
