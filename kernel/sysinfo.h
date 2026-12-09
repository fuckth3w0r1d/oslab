// 内核数据结构查询结果，由 sysinfo 系统调用填写到用户空间。

struct sysinfo {
  uint64 freemem;   // 空闲物理内存字节数
  uint64 nproc;     // 已分配进程数
  uint64 nsuperfree; // 空闲用户超级页数
  uint64 ticks;     // 时钟滴答数
  uint64 cpus;      // CPU 数量
};
