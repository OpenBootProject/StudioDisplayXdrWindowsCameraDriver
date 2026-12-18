// hevctest.c - decodes an Annex B .hevc file with hevcdec.dll, prints frame count / size / fps, checksum of last frame
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
typedef void* (*create_t)(void);
typedef int (*dec_t)(void*, const unsigned char*, int, unsigned char*, int, int*, int*);
int main(int argc, char** argv)
{
    HMODULE m = LoadLibraryA("hevcdec.dll");
    if (!m) { printf("load fail %lu\n", GetLastError()); return 1; }
    create_t cr = (create_t)GetProcAddress(m, "hevc_create");
    dec_t dc = (dec_t)GetProcAddress(m, "hevc_decode_stream");
    void* d = cr();
    FILE* f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char* buf = malloc(n); fread(buf, 1, n, f); fclose(f);
    unsigned char* out = malloc(4096 * 2304 * 3 / 2);
    // split into chunks at AUD-less boundaries: feed whole file in 64 KiB pieces (decoder is fed a raw stream)
    int frames = 0, w = 0, h = 0; LARGE_INTEGER a, b, fq; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&a);
    for (long off = 0; off < n; off += 16384) {
        int sz = (n - off) > 16384 ? 16384 : (int)(n - off);
        int r;
        while ((r = dc(d, buf + off, sz, out, 4096 * 2304 * 3 / 2, &w, &h)) == 1) { frames++; sz = 0; }
        if (r < 0 && r != -1094995529) printf("err %d\n", r);
    }
    QueryPerformanceCounter(&b);
    double s = (double)(b.QuadPart - a.QuadPart) / fq.QuadPart;
    unsigned sum = 0; for (int i = 0; i < w * h * 3 / 2; i++) sum = sum * 31 + out[i];
    printf("frames=%d size=%dx%d time=%.3fs (%.1f fps) lastsum=%08x\n", frames, w, h, s, frames / s, sum);
    return 0;
}

