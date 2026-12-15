#define SBRK_ERROR ((char *)-1)

struct stat;
struct sysinfo;
struct schedinfo;
struct kinfo;

// system calls
int fork(void);
int exit(int) __attribute__((noreturn));
int wait(int *);
int pipe(int *);
int write(int, const void *, int);
int read(int, void *, int);
int close(int);
int kill(int);
int exec(const char *, char **);
int open(const char *, int);
int mknod(const char *, short, short);
int unlink(const char *);
int fstat(int fd, struct stat *);
int link(const char *, const char *);
int mkdir(const char *);
int chdir(const char *);
int dup(int);
int getpid(void);
char *sys_sbrk(int, int);
int pause(int);
int uptime(void);
int sync(void);
int trace(uint64);
int interpose(uint64, char *);
int sigalarm(int, void (*)());
int sigreturn(void);
int symlink(const char *, const char *);
uint64 pgpte(void *);
void vmprint(void);
int rwlktest(int);
int pgaccess(void *, int, void *);
int ksupernpte(uint64 *, uint64 *);
int sysinfo(struct sysinfo *);
int backtrace(void);
int supercfg(int);
int kinfo(struct kinfo *);
int setpriority(int);
int getpriority(void);
int setsched(int, int);
int getsched(int, struct schedinfo *);
int schedlist(struct schedinfo *, int);

// ulib.c
int stat(const char *, struct stat *);
char *strcpy(char *, const char *);
void *memmove(void *, const void *, int);
char *strchr(const char *, char c);
int strcmp(const char *, const char *);
char *gets(char *, int max);
uint strlen(const char *);
void *memset(void *, int, uint);
int atoi(const char *);
int memcmp(const void *, const void *, uint);
void *memcpy(void *, const void *, uint);
char *sbrk(int);
char *sbrklazy(int);

// printf.c
void fprintf(int, const char *, ...) __attribute__((format(printf, 2, 3)));
void printf(const char *, ...) __attribute__((format(printf, 1, 2)));

// umalloc.c
void *malloc(uint);
void free(void *);

// ulib.c
int ugetpid(void);

// statistics.c
int statistics(void *, int);

// string helper
char *strstr(const char *, const char *);
