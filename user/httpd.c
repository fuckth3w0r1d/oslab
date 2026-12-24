#include "kernel/types.h"
#include "user/user.h"

#define HEAD(code, length) "HTTP/1.0 " code "\r\nContent-Type: text/plain\r\n" \
  "Content-Length: " length "\r\nConnection: close\r\n\r\n"
static const char ok[] = HEAD("200 OK", "15") "hello from xv6\n";
static const char missing[] = HEAD("404 Not Found", "10") "not found\n";
static const char bad[] = HEAD("400 Bad Request", "12") "bad request\n";
static const char large[] = HEAD("431 Request Header Fields Too Large", "10") "too large\n";

static const char *
request(int c)
{
  static char b[1025];
  int used = 0;
  while (used < 1024) {
    int n = tcp_recv(c, b+used, 1024-used);
    if (n <= 0) return bad;
    used += n;
    b[used] = 0;
    int end = 0;
    for (int i = 3; i < used; i++)
      if (!memcmp(b+i-3, "\r\n\r\n", 4)) { end = i+1; break; }
    if (!end) continue;
    if (end < 18 || memcmp(b, "GET /", 5)) return bad;
    char *v = strchr(b+4, ' ');
    if (!v || v+1-b > end-12 ||
        (memcmp(v+1, "HTTP/1.0\r\n", 10) && memcmp(v+1, "HTTP/1.1\r\n", 10)))
      return bad;
    return v == b+5 ? ok : missing;
  }
  return large;
}

int
main(int argc, char **argv)
{
  int port = argc > 1 ? atoi(argv[1]) : 8080;
  int limit = argc > 2 ? atoi(argv[2]) : 0;
  int s = tcp_socket();
  if (port < 1 || port > 65535 || tcp_bind(s, port) < 0 || tcp_listen(s) < 0) {
    fprintf(2, "httpd: listen failed\n");
    exit(1);
  }
  printf("httpd ready %d\n", port);
  for (int i = 0; !limit || i < limit; i++) {
    int c = tcp_accept(s);
    if (c < 0) exit(1);
    const char *reply = request(c);
    int n = tcp_send(c, reply, strlen(reply));
    printf("httpd %c%c%c sent=%d\n", reply[9], reply[10], reply[11], n);
    tcp_close(c);
  }
  tcp_close(s);
  exit(0);
}
