#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int main () {
    char buf[128];
    int n;
    while ((n = read(0, buf, sizeof(buf))) > 0)
    {
        write(1, buf, n);
    }
    exit(0);
}