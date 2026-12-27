/* Conway's Game of Life. Run it with: cc -run life.c */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define W 76
#define H 22

static char now[H][W], next[H][W];

static int neighbours(int y, int x)
{
    int dy, dx, n = 0;
    for (dy = -1; dy <= 1; dy++)
        for (dx = -1; dx <= 1; dx++)
            if (dy || dx)
                n += now[(y + dy + H) % H][(x + dx + W) % W];
    return n;
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 200, x, y, n;

    srand(time(NULL));
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            now[y][x] = rand() % 4 == 0;

    printf("\033[2J");
    while (rounds--) {
        printf("\033[H");
        for (y = 0; y < H; y++) {
            for (x = 0; x < W; x++)
                fputs(now[y][x] ? "\033[32m●" : " ", stdout);
            putchar('\n');
        }
        fflush(stdout);
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++) {
                n = neighbours(y, x);
                next[y][x] = n == 3 || (n == 2 && now[y][x]);
            }
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++)
                now[y][x] = next[y][x];
        msleep(80);
    }
    printf("\033[0m");
    return 0;
}
