#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  int port = argc > 1 ? atoi(argv[1]) : 9000;
  char data[] = "hello\0xv6";
  if (port < 1 || port > 65535 || bind(24000) < 0) exit(1);
  int pid = fork();
  if (pid == 0) {
    char buf[32];
    uint src;
    ushort sport;
    if (send(24000, 0x0a000202, port, data, sizeof data) < 0 ||
        recv(24000, &src, &sport, buf, sizeof buf) != sizeof data ||
        src != 0x0a000202 || sport != port || memcmp(data, buf, sizeof data))
      exit(1);
    exit(0);
  }
  int timer = fork();
  if (timer == 0) {
    pause(40);
    exit(1);
  }
  int status = 1;
  if (pid > 0 && timer > 0) {
    int first = wait(&status);
    kill(first == pid ? timer : pid);
    wait(0);
  } else if (pid > 0 || timer > 0) {
    kill(pid > 0 ? pid : timer);
    wait(0);
  }
  unbind(24000);
  printf("udpclient %s\n", status == 0 ? "OK" : "failed");
  exit(status);
}
