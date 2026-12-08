#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

void sieve(int pleft[2])
{
    close(pleft[1]);

    int n;

    // 读取当前管道中的第一个数字
    // 如果管道中已经没有数据，则结束递归
    if (read(pleft[0], &n, sizeof(int)) != sizeof(int))
    {
        close(pleft[0]);
        return;
    }

    printf("prime %d\n", n);

    int pright[2];

    if (pipe(pright) < 0)
    {
        close(pleft[0]);
        exit(1);
    }

    int pid = fork();

    if (pid == 0)
    {
        // 子进程不需要左侧管道
        close(pleft[0]);

        // 对右侧管道中的数据继续筛选
        sieve(pright);

        exit(0);
    }
    else if (pid > 0)
    {
        // 父进程只负责向右侧管道写入数据
        close(pright[0]);

        int m;

        while (read(pleft[0], &m, sizeof(int)) == sizeof(int))
        {
            // 将不能被当前素数整除的数字传给子进程
            if (m % n != 0)
            {
                write(pright[1], &m, sizeof(int));
            }
        }

        close(pleft[0]);

        // 关闭写端，使子进程能够读取到 eof
        close(pright[1]);

        wait(0);
    }
    else
    {
        printf("fork error\n");

        close(pleft[0]);
        close(pright[0]);
        close(pright[1]);

        exit(1);
    }
}

int main()
{
    int p[2];

    if (pipe(p) < 0)
    {
        exit(1);
    }

    for (int i = 2; i < 41; i++)
    {
        write(p[1], &i, sizeof(int));
    }

    sieve(p);

    exit(0);
}