// Format of an ELF executable file

#define ELF_MAGIC 0x464C457FU // "\x7FELF" in little endian

// File header
struct elfhdr {
  uint magic; // must equal ELF_MAGIC
  uchar elf[12];
  ushort type;
  ushort machine;
  uint version;
  uint64 entry;
  uint64 phoff;
  uint64 shoff;
  uint flags;
  ushort ehsize;
  ushort phentsize;
  ushort phnum;
  ushort shentsize;
  ushort shnum;
  ushort shstrndx;
};

// Program section header
struct proghdr {
  uint32 type;
  uint32 flags;
  uint64 off;
  uint64 vaddr;
  uint64 paddr;
  uint64 filesz;
  uint64 memsz;
  uint64 align;
};

// Values for elfhdr type
#define ELF_ET_EXEC 2
#define ELF_ET_DYN  3

// Values for Proghdr type
#define ELF_PROG_LOAD    1
#define ELF_PROG_DYNAMIC 2

// Flag bits for Proghdr flags
#define ELF_PROG_FLAG_EXEC  1
#define ELF_PROG_FLAG_WRITE 2
#define ELF_PROG_FLAG_READ  4

#define DT_NULL    0
#define DT_RELA    7
#define DT_RELASZ  8
#define DT_RELAENT 9

#define R_RISCV_RELATIVE 3
#define ELF64_R_TYPE(i)  ((i) & 0xffffffffUL)

struct elf64_dyn {
  long d_tag;
  uint64 d_val;
};

struct elf64_rela {
  uint64 r_offset;
  uint64 r_info;
  long r_addend;
};
