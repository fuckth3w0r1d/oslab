#include "kernel/types.h"
#include "user/user.h"
void seive(int pleft[2]) __attribute__((noreturn));
void seive(int pleft[2])
{
	close(pleft[1]);
	int n;
	int flag = read(pleft[0],&n,4);
	if(!flag)	//no number in pipe
	{
		close(pleft[0]);
		exit(0);
	}
	printf("%d is prime number\n",n);
	
	//open a new pipe
	int pright[2];
	pipe(pright);

	int pid = fork();
	if(pid == 0)	//son
	{
		seive(pright);
	}
	else if(pid > 0)	//parent
	{
		//seive the prime
		int m;
		while(read(pleft[0],&m,4) && m!=-1)
		{
			if(m%n)		//m is prime
			{
				write(pright[1],&m,4);
			}
		}
		close(pleft[1]);
		close(pright[0]);
		close(pright[1]);
		wait(0);
	}
	else	//fork error
	{
		printf("fork error\n!");
		exit(pid);
	}
	exit(0);
	
}

int main()
{
	int p[2];
    pipe(p);
    int i;
    for(i = 2; i < 41; i++)
	{
		write(p[1],&i,4);
	}
    seive(p);
    exit(0);
}
