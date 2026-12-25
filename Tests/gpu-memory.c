// Whether the Raspberry Pi 5's GPU would see all that X51/Web/GpuCard.c makes for it: with a pretended driver, whose
// GPU sees a program's memory only as it was when it was settled. Tests/gpu.sh runs it; it needs no Raspberry Pi.
// Its number is for random things, and with a second word shares are refused now and then.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
static ssize_t fakeWrite(int f, const void *b, size_t n); static ssize_t fakeRead(int f, void *b, size_t n); static int fakeOpen(const char *p, int f){(void)p;(void)f;return 77;}
#define write fakeWrite
#define read fakeRead
#define open fakeOpen
#include "Web/GpuCard.c"
#undef write
#undef read
#undef open
// The GPU's view: `gpu`. The program's: its shares. They only meet when settled.
static uint8_t *gpu, *mapped[PIECES], kept[PIECES], startOf[PIECES]; static struct { uint8_t *p; uint32_t n; } shares[400]; static int shareCount, liveShares, mostShares, refuse; static GpuOrder moving; static uint32_t movedAt, left; static long shows, keeps, putCount, takes, settles;
#define DIE(...) do { printf(__VA_ARGS__); puts(""); abort(); } while (0)
void *x51CreateShare(uint32_t n, enum X51ShareKind k, uint32_t *id) { (void)k; *id = 1; if (n > 96u<<20 || refuse && rand() % 2 || liveShares > 150) return NULL; uint8_t *p = mmap(0, n, 3, MAP_ANON|MAP_PRIVATE, -1, 0); for (int i = 0; i < 400; i++) if (!shares[i].p) { shares[i].p = p; shares[i].n = n; if (++liveShares > mostShares) mostShares = liveShares; return p; } abort(); }
int x51UnmapShare(void *m) { for (int i = 0; i < 400; i++) if (shares[i].p == m) { for (uint32_t q = 0; q < PIECES; q++) if (mapped[q] >= shares[i].p && mapped[q] < shares[i].p + shares[i].n) DIE("unmapped while shown"); munmap(m, shares[i].n); shares[i].p = NULL; liveShares--; return 0; } abort(); }
static void settle(const GpuOrder *o) { for (int w = 0; w < GPU_SETTLES; w++) { uint32_t a = o->settles[w][0], n = o->settles[w][1]; while (n) { uint32_t part = GPU_PIECE - a % GPU_PIECE; if (part > n) part = n; if (mapped[a / GPU_PIECE]) memcpy(gpu + a, mapped[a / GPU_PIECE] + a % GPU_PIECE, part); a += part; n -= part; } } }
static ssize_t fakeWrite(int f, const void *b, size_t n) { (void)f;
  if (left) { memcpy(gpu + movedAt, b, n); movedAt += n; left -= n; return n; }
  const GpuOrder *o = b; if (n != sizeof *o) DIE("size"); uint32_t p = o->address / GPU_PIECE, c = o->byteCount / GPU_PIECE;
  switch (o->kind) {
  case GpuShow: { uint8_t *m = NULL; shows++; for (int i = 0; i < 400; i++) if (shares[i].p && (uint32_t)(uintptr_t)shares[i].p == o->aim) m = shares[i].p; if (!m) DIE("no share"); for (uint32_t i = 0; i < c; i++) { if (kept[p+i]) DIE("twice"); kept[p+i] = 1; mapped[p+i] = m + i * GPU_PIECE; startOf[p+i] = !i; } break; }
  case GpuKeep: keeps++; for (uint32_t i = 0; i < c; i++) { if (kept[p+i]) DIE("twice"); kept[p+i] = 1; } break;
  case GpuGiveBack: if (mapped[p] && !startOf[p]) DIE("not whole"); for (uint32_t i = 0; i < c; i++) { kept[p+i] = 0; mapped[p+i] = NULL; } break;
  case GpuPut: case GpuTake: putCount += o->kind == GpuPut; takes += o->kind == GpuTake; for (uint32_t a = p; a <= (o->address + o->byteCount - 1) / GPU_PIECE; a++) if (!kept[a] || mapped[a]) DIE("not the driver's"); movedAt = o->address; left = o->byteCount; break;
  case GpuSettle: settles++; settle(o); break;
  case GpuRun: settle(o); break;
  default: DIE("kind"); }
  return n; }
static ssize_t fakeRead(int f, void *b, size_t n) { (void)f; memcpy(b, gpu + movedAt, n); movedAt += n; left -= n; return n; }
int main(int c, char **v) { srand(c > 1 ? atoi(v[1]) : 1); refuse = c > 2; gpu = mmap(0, GPU_MEMORY_END, 3, MAP_ANON|MAP_PRIVATE|MAP_NORESERVE, -1, 0);
  static CardHost host; if (!openGpu(&host)) DIE("open");
  enum { N = 300 }; static struct { uint8_t *bytes; uint32_t size, w, h; } want[N]; long checked = 0;
  for (int step = 0; step < 30000; step++) { int i = rand() % N; uint32_t name = i + 1; int isTexture = i % 3 == 0;
    if (want[i].bytes && rand() % 4 == 0) { if (isTexture) forgetTexture(name); else { Named *t = thingOf(name, BufferThing); giveBlock(&t->buffer); *t = (Named){ .kind = NoThing }; } free(want[i].bytes); want[i].bytes = NULL; }
    else if (isTexture) { int isNew = !want[i].bytes; if (isNew) { uint32_t big = rand() % 400 == 0 ? 4096 : rand() % 20 ? 200 : 1100; want[i].w = 1 + rand() % big; want[i].h = 1 + rand() % big; want[i].size = want[i].w * want[i].h * 4; FacetTextureCommand t = { .name = name, .shape = FacetFlat, .format = FacetBytes, .width = want[i].w, .height = want[i].h, .depth = 1, .levels = 1, .samples = 1 }; if (!makeTexture(&t)) { continue; } want[i].bytes = calloc(1, want[i].size); }
      uint32_t first = isNew ? 0 : rand() % want[i].h, rows = isNew ? want[i].h : 1 + rand() % (want[i].h - first); uint8_t *at = want[i].bytes + first * want[i].w * 4; for (uint32_t b = 0; b < rows * want[i].w; b++) ((uint32_t *)at)[b] = rand();
      FacetTexelsCommand t = { .name = name, .firstRow = first, .rowCount = rows }; if (!moveTexels(&t, at, rows * want[i].w * 4, 0)) DIE("texels"); }
    else { int isNew = !want[i].bytes; if (isNew) { want[i].size = 1 + rand() % (rand() % 10 ? 30000 : 3000000); want[i].bytes = calloc(1, want[i].size); }
      uint32_t o = isNew ? 0 : rand() % want[i].size, n = isNew ? want[i].size : 1 + rand() % (want[i].size - o); for (uint32_t b = 0; b < n; b++) want[i].bytes[o + b] = rand();
      FacetBufferCommand t = { .name = name, .size = want[i].size, .offset = o, .byteCount = n }; if (!putBuffer(&t, want[i].bytes + o)) DIE("buffer"); }
    if (step % 500) continue;
    settleWritten();        // as a run does
    for (int k = 0; k < N; k++) if (want[k].bytes) { checked++;
      if (k % 3) { if (memcmp(gpu + thingOf(k + 1, BufferThing)->buffer.address, want[k].bytes, want[k].size)) DIE("the GPU sees something else in buffer %d", k); }
      else { Texture *t = textureOf(k + 1); uint8_t *own = malloc(want[k].size); moveRows(t, &t->layout, 0, gpu + t->block.address + placeOfTexel(&t->layout, 0, 0, 0, 0), own, 4, 0, want[k].h, 1); if (memcmp(own, want[k].bytes, want[k].size)) DIE("the GPU sees something else in texture %d", k); 
        for (uint32_t b = 0; b < 64; b++) gpu[t->block.address + b] = ~gpu[t->block.address + b], mapped[t->block.address / GPU_PIECE] ? mapped[t->block.address / GPU_PIECE][t->block.address % GPU_PIECE + b] = gpu[t->block.address + b] : 0;   // as if it had drawn there
        FacetTexelsCommand c2 = { .name = k + 1, .rowCount = want[k].h }; if (!moveTexels(&c2, want[k].bytes, want[k].size, 1)) DIE("back"); free(own); } }
  }
  printf("ok: %ld things compared; %ld shows, %ld keeps, %ld puts, %ld takes, %ld settles; most shares %d, slabs %d\n", checked, shows, keeps, putCount, takes, settles, mostShares, memory.slabCount); }
