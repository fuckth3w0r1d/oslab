// On-disk file system format.
// Both the kernel and user programs use this header file.

#define ROOTINO 1    // root i-number
#define BSIZE   1024 // block size

// Disk layout:
// [ boot block | super block | log | inode blocks |
//                                          free bit map | data blocks]
//
// mkfs computes the super block and builds an initial file system. The
// super block describes the disk layout:
struct superblock {
  uint magic;      // Must be FSMAGIC
  uint size;       // Size of file system image (blocks)
  uint nblocks;    // Number of data blocks
  uint ninodes;    // Number of inodes.
  uint nlog;       // Number of log blocks
  uint logstart;   // Block number of first log block
  uint inodestart; // Block number of first inode block
  uint bmapstart;  // Block number of first free map block
};

#define FSMAGIC 0x10203040

#define NDIRECT   11
#define NINDIRECT (BSIZE / sizeof(uint))
#define NDINDIRECT (NINDIRECT * NINDIRECT) // 二级间接块可覆盖的块数
#define MAXFILE   (NDIRECT + NINDIRECT + NDINDIRECT)
#define MAXSYMLINK 10   // 一次路径解析中最多跟随的符号链接数
#define NLINK_MAX 32767 // nlink is a short; refuse links past its maximum

#define MODE_W_OTHER 0x1
#define MODE_EXEC    0x2

// On-disk inode structure
struct dinode {
  short type;                // File type
  uchar major;               // Major device number (T_DEVICE only)
  uchar minor;               // Minor device number (T_DEVICE only)
  uchar uid;
  uchar mode;
  short nlink;               // Number of links to inode in file system
  uint size;                 // Size of file (bytes)
  uint addrs[NDIRECT + 2];   // 直接块、一级间接块、二级间接块的地址
};

// Inodes per block.
#define IPB (BSIZE / sizeof(struct dinode))

// Block containing inode i
#define IBLOCK(i, sb) ((i) / IPB + sb.inodestart)

// Bitmap bits per block
#define BPB (BSIZE * 8)

// Block of free map containing bit for block b
#define BBLOCK(b, sb) ((b) / BPB + sb.bmapstart)

// Directory is a file containing a sequence of dirent structures.
#define DIRSIZ 14

// The name field may have DIRSIZ characters and not end in a NUL
// character.
struct dirent {
  ushort inum;
  char name[DIRSIZ] __attribute__((nonstring));
};
