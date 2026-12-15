#define NPROC 128                // maximum number of processes
#define NCPU        8                 // maximum number of CPUs
#define NOFILE      16                // open files per process
#define NFILE       100               // open files per system
#define NINODE      50                // maximum number of active i-nodes
#define NDEV        10                // maximum major device number
#define ROOTDEV     1                // device number of file system root disk
#define MAXARG      32                // max exec arguments
#define MAXOPBLOCKS 30                // max # of blocks any FS op writes
#define LOGBLOCKS   (MAXOPBLOCKS * 3) // max data blocks in on-disk log
#define NBUF        (MAXOPBLOCKS * 3 + 6) // size of disk block cache
#define FSSIZE      200000            // size of file system in blocks
#define MAXPATH     128               // maximum file path name
#define USERSTACK   2                 // user stack pages
#define NSUPERPG    32                // 超级页池大小（2MB 为单位）
#define MAXVMA      32                // 每个进程的 VMA 上限
