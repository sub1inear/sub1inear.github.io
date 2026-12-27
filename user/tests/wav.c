/* Writes a WAV file with a 1000 Hz tone on the left: 11025 Hz, 8 bits, stereo. */
#include <math.h>
#include <stdio.h>
static void le(FILE *f, unsigned long v, int n) { while (n--) { putc((int)(v & 255), f); v >>= 8; } }
int main(int argc, char **argv) {
    int i, n = 11025;
    FILE *f = fopen(argv[1], "wb");
    if (argc < 2 || !f) return 1;
    fputs("RIFF", f); le(f, 36 + n * 2, 4); fputs("WAVEfmt ", f); le(f, 16, 4); le(f, 1, 2); le(f, 2, 2);
    le(f, 11025, 4); le(f, 22050, 4); le(f, 2, 2); le(f, 8, 2); fputs("data", f); le(f, n * 2, 4);
    for (i = 0; i < n; i++) { putc(128 + (int)(100 * sin(i * 2 * 3.14159265 * 1000 / 11025)), f); putc(128, f); }
    return fclose(f);
}
