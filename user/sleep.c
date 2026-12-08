#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int main (int argc, char *argv[]) {
    if (argc != 2) {
        printf("Usage: %s <tick>\n", argv[0]);
        exit(1);
    }

    int tick = atoi(argv[1]);
    printf("Sleeping for %d ticks...\n", tick);
    pause(tick);
    printf("Woke up after %d ticks!\n", tick);
    exit(0);
}