// Host test of the AV1 decoder switch. The pretend driver behaves like iris where it matters: every open() is its own
// session, the codec is fixed when a session's first buffers are made, S_FMT is refused while buffers exist, each session
// has its own memory, and mappings show offset 0 in /proc/self/maps (vb2_mmap clears vm_pgoff). gcc -O1 -g -std=gnu11 -I$VK_INC av1_test.c -o av1_test -ldl -lpthread
#include "slp_layer.c"
#include <sys/mman.h>
#define LEN 8847360u
#define NB 16
typedef struct { int bfd[16]; ino_t ino; uint32_t fmt, chip; int streaming, count, sub, q, qok, wrong, ctrl; uint64_t base; } sess;
static sess S[32]; static int nS, no_av1, fail_map, opens, ep_real; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static sess *of(int fd) { struct stat st; if (fstat(fd, &st) != 0) return NULL; for (int i = 0; i < nS; ++i) if (S[i].ino == st.st_ino) return &S[i]; return NULL; }
static int bufs; // one memory file per buffer, so that each maps from offset 0
static int stub_open(const char *p, int fl, ...)
{
    if (strcmp(p, "/dev/video22")) { errno = ENOENT; return -1; }
    int fd = memfd_create("session", (fl & O_CLOEXEC) ? MFD_CLOEXEC : 0); (void)bufs;
    struct stat st; fstat(fd, &st); sess *s = &S[nS]; memset(s, 0, sizeof(*s)); s->ino = st.st_ino; s->fmt = V4L2_PIX_FMT_H264; s->ctrl = 5; s->base = (uint64_t)(nS % 3) * 0x100000; for (int i = 0; i < 16; ++i) { s->bfd[i] = memfd_create("dec", MFD_CLOEXEC); if (ftruncate(s->bfd[i], (LEN + 4095) & ~4095u) != 0) return -1; } nS++; opens++;
    if (fl & O_NONBLOCK) fcntl(fd, F_SETFL, O_NONBLOCK); return fd;
}
static uint64_t off_of(sess *s, int i) { return s->base + (uint64_t)i * ((LEN + 4095) & ~4095u); }
static uint32_t data_codec(const uint8_t *h) { return h[0] == 0x12 ? V4L2_PIX_FMT_AV1 : V4L2_PIX_FMT_HEVC; }
static uint32_t last_bytes; static int cap_next;
static int stub_ioctl(int fd, unsigned long req, ...)
{
    va_list ap; va_start(ap, req); void *arg = va_arg(ap, void *); va_end(ap);
    sess *s = of(fd); if (!s) { errno = EBADF; return -1; }
    if (req == VIDIOC_G_FMT || req == VIDIOC_S_FMT) {
        struct v4l2_format *f = arg;
        if (req == VIDIOC_S_FMT) { if (s->count) { errno = EBUSY; return -1; } if (no_av1 && f->fmt.pix_mp.pixelformat == V4L2_PIX_FMT_AV1) { errno = EINVAL; return -1; } s->fmt = f->fmt.pix_mp.pixelformat; }
        f->fmt.pix_mp.width = 1536; f->fmt.pix_mp.height = 6144; f->fmt.pix_mp.pixelformat = s->fmt; f->fmt.pix_mp.plane_fmt[0].sizeimage = LEN; return 0; }
    if (req == VIDIOC_REQBUFS) { struct v4l2_requestbuffers *r = arg; s->count = (int)r->count; if (r->count && !s->chip) s->chip = s->fmt; return 0; }
    if (req == VIDIOC_QUERYBUF) { struct v4l2_buffer *b = arg; if ((int)b->index >= s->count) { errno = EINVAL; return -1; } b->m.planes[0].m.mem_offset = (uint32_t)off_of(s, (int)b->index); b->m.planes[0].length = LEN; return 0; }
    if (req == VIDIOC_STREAMON) { s->streaming = 1; return 0; }
    if (req == VIDIOC_STREAMOFF) { s->streaming = 0; return 0; }
    if (req == VIDIOC_SUBSCRIBE_EVENT) { s->sub = 1; return 0; }
    if (req == VIDIOC_QUERYCTRL) { struct v4l2_queryctrl *q = arg; if ((q->id & 0x0fffffff) >= 0x990001) { errno = EINVAL; return -1; } q->id = 0x990001; q->type = V4L2_CTRL_TYPE_INTEGER; q->flags = 0; q->default_value = 5; strcpy((char *)q->name, "Test"); return 0; }
    if (req == VIDIOC_G_CTRL) { ((struct v4l2_control *)arg)->value = s->ctrl; return 0; }
    if (req == VIDIOC_S_CTRL) { s->ctrl = ((struct v4l2_control *)arg)->value; return 0; }
    if ((req == VIDIOC_QBUF || req == VIDIOC_DQBUF) && ((struct v4l2_buffer *)arg)->type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE) { struct v4l2_buffer *b = arg; if (req == VIDIOC_DQBUF) { b->index = (uint32_t)cap_next; b->m.planes[0].bytesused = 1000; b->flags = 0; } return 0; }
    if (req == VIDIOC_QBUF) { struct v4l2_buffer *b = arg; uint8_t h[4096];     // what the chip would read
        if (!s->streaming || pread(s->bfd[b->index], h, sizeof(h), 0) != sizeof(h)) return -1;
        int ok = 1; for (int i = 16; i < 4096; ++i) ok &= h[i] == (uint8_t)(b->index * 7 + 1);
        pthread_mutex_lock(&mu); last_bytes = b->m.planes[0].bytesused; s->q++; s->qok += ok; s->wrong += data_codec(h) != s->chip; pthread_mutex_unlock(&mu); return 0; }
    errno = ENOTTY; return -1;
}
static void *stub_mmap(void *a, size_t n, int pr, int fl, int fd, off_t o) { if (fail_map && (fl & MAP_FIXED) && --fail_map == 0) { errno = ENOMEM; return MAP_FAILED; } sess *s = of(fd); if (!s) return mmap(a, n, pr, fl, fd, o); for (int i = 0; i < s->count; ++i) if (off_of(s, i) == (uint64_t)o) return mmap(a, n, pr, fl, s->bfd[i], 0); errno = EINVAL; return MAP_FAILED; }
static int ep_del, ep_add; static uint64_t ep_data;
static int stub_epoll(int e, int op, int fd, struct epoll_event *ev) { (void)e; (void)fd; if (op == EPOLL_CTL_DEL) ep_del++; else { ep_add++; ep_data = ev->data.u64; } return 0; }
static int fails;
#define CHECK(c, ...) do { if (c) printf("  ok   " __VA_ARGS__); else { printf("  FAIL " __VA_ARGS__); fails++; } printf("\n"); } while (0)
static uint8_t *vm[NB]; static int F;
static void frame(int i, int av1) { memset(vm[i], i * 7 + 1, 300000); if (av1) memcpy(vm[i], "\x12\x00\x0a\x0b", 4); else memcpy(vm[i], "\0\0\0\1", 4); }
static int queue(int i) { struct v4l2_plane pl[1] = {{0}}; pl[0].bytesused = 300000; struct v4l2_buffer b; memset(&b, 0, sizeof(b)); b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE; b.index = (uint32_t)i; b.m.planes = pl; b.length = 1; return hook_ioctl(F, VIDIOC_QBUF, &b); }
static void *thr(void *a) { return (void *)(intptr_t)queue((int)(intptr_t)a); }
static void setup(int hooked)     // what vrlink does
{
    uint32_t t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE; int (*io)(int, unsigned long, ...) = hooked ? hook_ioctl : stub_ioctl;
    struct v4l2_event_subscription es; memset(&es, 0, sizeof(es)); es.type = V4L2_EVENT_SOURCE_CHANGE; io(F, VIDIOC_SUBSCRIBE_EVENT, &es);
    struct v4l2_format f; memset(&f, 0, sizeof(f)); f.type = t; f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_HEVC; io(F, VIDIOC_S_FMT, &f);
    struct v4l2_control c = {0x990001, 9}; io(F, VIDIOC_S_CTRL, &c);
    struct v4l2_requestbuffers r; memset(&r, 0, sizeof(r)); r.type = t; r.count = NB; io(F, VIDIOC_REQBUFS, &r);
    for (int i = 0; i < NB; ++i) { struct v4l2_plane pl[1] = {{0}}; struct v4l2_buffer b; memset(&b, 0, sizeof(b)); b.type = t; b.index = (uint32_t)i; b.m.planes = pl; b.length = 1; io(F, VIDIOC_QUERYBUF, &b);
        vm[i] = (hooked ? hook_mmap : stub_mmap)(NULL, LEN, PROT_READ | PROT_WRITE, MAP_SHARED, F, pl[0].m.mem_offset); }
    io(F, VIDIOC_STREAMON, &t);
}
static void teardown(void) { uint32_t t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE; hook_ioctl(F, VIDIOC_STREAMOFF, &t); for (int i = 0; i < NB; ++i) hook_munmap(vm[i], LEN); struct v4l2_requestbuffers r; memset(&r, 0, sizeof(r)); r.type = t; hook_ioctl(F, VIDIOC_REQBUFS, &r); }
static int leaks(void) { int n = 0; char p[64], t[128]; for (int i = 3; i < 200; ++i) { snprintf(p, sizeof(p), "/proc/self/fd/%d", i); ssize_t k = readlink(p, t, 127); if (k > 0) { t[k] = 0; n += strstr(t, "memfd:session") != NULL; } } return n; }
static void fill(int av1) { for (int i = 0; i < NB; ++i) frame(i, av1); }
// the rebuild, as calls into a pretend decoder library
static slpd_pk_layout_l got; static int n_unpack;
static void *st_create(char *m, size_t n) { snprintf(m, n, "stub"); return (void *)1; }
static int st_import(void *u, int fd, uint32_t w, uint32_t h, uint32_t f, uint64_t m, const uint64_t *o, const uint64_t *p, uint64_t s, char *e, size_t n) { (void)u; (void)fd; (void)w; (void)h; (void)f; (void)m; (void)o; (void)p; (void)s; (void)e; (void)n; return 7; }
static void st_release(void *u, int t) { (void)u; (void)t; }
static int st_unpack(void *u, int t, const slpd_pk_layout_l *l, double *ms, char *e, size_t n) { (void)u; (void)t; (void)e; (void)n; *ms = 1; got = *l; n_unpack++; return 0; }
static int st_export(void *u, int t, slpd_rgba_l *o, char *e, size_t n) { (void)u; (void)t; (void)e; (void)n; o->fd = -1; return 0; }
// a frame as RuBi's PC part sends it: layout bytes 00 03 after two zeros (768 wide), which HEVC's rules would change
static int packed(int i, int mode, int w, int h, int hp)
{
    uint8_t t[32] = {0x2a, 30, 31}; memcpy(t + 3, k_pk_uuid, 16); t[19] = (uint8_t)mode; uint16_t v[5] = {(uint16_t)w, (uint16_t)h, (uint16_t)hp, (uint16_t)(hp - h), 0x5a5a}; memcpy(t + 21, v, 10); t[31] = 0x80;
    frame(i, 1); memcpy(vm[i] + 300000 - 32, t, 32); return queue(i);
}
static void show(int k, int capfd)    // one decoded picture through the capture queue
{
    struct v4l2_plane pl[1] = {{0}}; struct v4l2_buffer b; memset(&b, 0, sizeof(b)); b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; b.memory = V4L2_MEMORY_DMABUF; b.index = (uint32_t)k; b.m.planes = pl; b.length = 1; pl[0].m.fd = capfd;
    hook_ioctl(F, VIDIOC_QBUF, &b); cap_next = k; hook_ioctl(F, VIDIOC_DQBUF, &b);
}
static int colour(void)      // one packed stream, first frame already queued
{
    int cf = memfd_create("surface", MFD_CLOEXEC); uint64_t off[2] = {0, 0}, pit[2] = {1024, 1024}; fc_rep rep; int give = -1; memset(&rep, 0, sizeof(rep));
    pk_note_export(cf, 768, 4608, VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16, 0, off, pit, 1000);
    fc_req q = {FC_MAGIC, FC_GET, fd_inode(cf)}; int s = pk_serve(&q, &rep, &give); q.op = FC_ACK; pk_serve(&q, &rep, &give); memset(&got, 0, sizeof(got)); n_unpack = 0; show(2, cf); close(cf);
    return s == 1 && n_unpack == 1 && got.mode == 4 && got.width == 768 && got.height == 3072 && got.packed_height == 4608 && got.strip == 1536;
}
// Colour off and back on, again and again, as vrlink does it: new surfaces each time, 16 of them, shown in turn. The
// unpacker stand-in hands out real indices here, so that a picture is only counted if it goes to the surface's own image.
static int ti_used[256], ti_live, ti_wrong, ti_want;
static int ti_import(void *u, int fd, uint32_t w, uint32_t h, uint32_t f, uint64_t m, const uint64_t *o, const uint64_t *p, uint64_t s, char *e, size_t n) { (void)u; (void)fd; (void)w; (void)h; (void)f; (void)m; (void)o; (void)p; (void)s; (void)e; (void)n; for (int i = 0; i < 256; ++i) if (!__atomic_exchange_n(&ti_used[i], 1, __ATOMIC_SEQ_CST)) { __atomic_add_fetch(&ti_live, 1, __ATOMIC_SEQ_CST); return i; } return -1; }
static void ti_release(void *u, int t) { (void)u; ti_used[t] = 0; __atomic_add_fetch(&ti_live, -1, __ATOMIC_SEQ_CST); }
static int ti_unpack(void *u, int t, const slpd_pk_layout_l *l, double *ms, char *e, size_t n) { (void)u; (void)l; (void)e; (void)n; *ms = 1; n_unpack++; ti_wrong += !ti_used[t] || (ti_want >= 0 && t != ti_want); return 0; }
static int ti_exported; static int ti_export(void *u, int t, slpd_rgba_l *o, char *e, size_t n) { (void)u; (void)e; (void)n; ti_exported = t; o->fd = -1; return 0; }
static int toggles(int rounds)
{
    int cf[16], tgt[16], good = 1; uint64_t off[2] = {0, 0}, pit[2] = {1024, 1024};
    for (int k = 0; k < rounds; ++k) for (int on = 0; on < 2; ++on) {
        int hp = !on ? 3072 : k % 5 == 4 ? 4096 : 4608;      // now and then 4:2:2
        struct v4l2_requestbuffers r; memset(&r, 0, sizeof(r)); r.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        if (on) packed(k % NB, k % 5 == 4 ? 1 : 4, 768, 3072, hp); else { frame(k % NB, 1); queue(k % NB); }
        pk_ioctl(F, VIDIOC_REQBUFS, &r, 0, 0); r.count = 16; pk_ioctl(F, VIDIOC_REQBUFS, &r, 0, 0);
        for (int i = 0; i < 16; ++i) { cf[i] = memfd_create("surface", MFD_CLOEXEC); pk_note_export(cf[i], 768, (uint32_t)hp, VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16, 0, off, pit, 1000);
            fc_rep rep; int give = -1; memset(&rep, 0, sizeof(rep)); fc_req q = {FC_MAGIC, FC_GET, fd_inode(cf[i])}; tgt[i] = -1;
            if (pk_serve(&q, &rep, &give) && rep.status == FC_OK) { tgt[i] = ti_exported; q.op = FC_ACK; pk_serve(&q, &rep, &give); } }
        n_unpack = 0; ti_wrong = 0;
        for (int i = 0; i < 16; ++i) { ti_want = tgt[i]; show(i, cf[i]); }
        if (n_unpack != (on ? 16 : 0) || ti_wrong || ti_live > 32) { if (good) printf("       round %d, colour %s: %d of 16 pictures rebuilt, %d into a wrong image, %d images kept\n", k + 1, on ? "on" : "off", n_unpack, ti_wrong, ti_live); good = 0; }
        for (int i = 0; i < 16; ++i) close(cf[i]);
    }
    return good;
}
int main(void)
{
    setenv("HOME", "/nonexistent", 1);
    real_open = stub_open; real_ioctl = (pfn_ioctl)stub_ioctl; real_close = close; real_mmap = stub_mmap; real_munmap = munmap; real_fcntl = fcntl; real_epoll_ctl = stub_epoll; g_av1_mapname = "/memfd:dec";
    FILE *a = fopen("/tmp/slp_decode", "w"); if (a) fclose(a);
    snprintf(g_decoder_path, sizeof(g_decoder_path), "/dev/video22");
    printf("1. AV1 stream, two frames queued at once\n"); F = hook_open("/dev/video22", O_RDWR | O_NONBLOCK | O_CLOEXEC); int f0 = F; setup(1); fill(1); uint8_t *at = vm[3];
    pthread_t p1, p2; pthread_create(&p1, 0, thr, (void *)3); pthread_create(&p2, 0, thr, (void *)4); void *r1, *r2; pthread_join(p1, &r1); pthread_join(p2, &r2); sess *s = of(F);
    CHECK(!r1 && !r2 && nS == 2 && s == &S[1] && s->chip == V4L2_PIX_FMT_AV1 && s->streaming && s->sub && s->count == NB, "one new session, set up for AV1, streaming");
    CHECK(s->q == 2 && s->qok == 2 && !s->wrong && S[0].q == 0, "both frames intact, both to the AV1 session");
    CHECK(vm[3] == at && F == f0 && s->ctrl == 9 && (fcntl(F, F_GETFL) & O_NONBLOCK) && (fcntl(F, F_GETFD) & FD_CLOEXEC), "same fd, addresses, flags and control values");
    CHECK(leaks() == 1, "the old session is gone"); for (int i = 5; i < 12; ++i) queue(i); CHECK(s->qok == 9, "frames already waiting in other buffers survived");
    for (int k = 0; k < 200; ++k) { frame(k % NB, 1); queue(k % NB); } CHECK(s->q == 209 && s->qok == 209 && !s->wrong, "200 more frames through the same mappings");
    printf("2. vrlink sets the same decoder up again: AV1, then HEVC\n"); teardown(); setup(1); fill(1); queue(0); s = of(F); CHECK(s->q == 1 && s->qok == 1 && !s->wrong && s->chip == V4L2_PIX_FMT_AV1, "AV1 again");
    teardown(); setup(1); fill(0); queue(0); s = of(F); CHECK(s->q == 1 && s->qok == 1 && !s->wrong && s->chip == V4L2_PIX_FMT_HEVC && g_cand.fd == -1, "HEVC after AV1"); teardown(); hook_close(F); CHECK(leaks() == 0 && g_av1_fd == -1, "closed");
    printf("3. plain HEVC stream\n"); int o = opens; F = hook_open("/dev/video22", O_RDWR | O_NONBLOCK); setup(1); fill(0); queue(1); s = of(F); CHECK(opens == o + 1 && s->qok == 1 && !s->wrong && g_cand.fd == -1, "left alone"); teardown(); hook_close(F);
    printf("4. decoder without AV1\n"); no_av1 = 1; F = hook_open("/dev/video22", O_RDWR | O_NONBLOCK); setup(1); fill(1); queue(2); s = of(F); CHECK(s->chip == V4L2_PIX_FMT_HEVC && s->streaming && s->qok == 1 && leaks() == 1, "vrlink's session untouched, no crash"); no_av1 = 0; teardown(); hook_close(F);
    printf("5. moving the 7th buffer fails\n"); fail_map = 7; F = hook_open("/dev/video22", O_RDWR | O_NONBLOCK); setup(1); fill(1); queue(2); s = of(F); CHECK(s->chip == V4L2_PIX_FMT_HEVC && s->qok == 1 && leaks() == 1, "all buffers moved back"); for (int i = 3; i < 10; ++i) { frame(i, 0); queue(i); } CHECK(s->qok == 8, "and still in use by vrlink"); teardown(); hook_close(F);
    printf("6. decoder opened before the layer was loaded\n"); F = stub_open("/dev/video22", O_RDWR | O_NONBLOCK); setup(0); track(F, "/dev/video22"); emu_adopt_existing(F); fill(1); queue(1); for (int i = 0; i < NB; ++i) { frame(i, 1); queue(i); } s = of(F);
    CHECK(s->chip == V4L2_PIX_FMT_AV1 && s->qok == 17 && !s->wrong && g_own_fd == -1 && leaks() == 1, "switched; %d of 17 frames right, all 16 buffers used", s->qok);
    pthread_create(&p1, 0, thr, (void *)3); pthread_create(&p2, 0, thr, (void *)4); pthread_join(p1, &r1); pthread_join(p2, &r2); CHECK(s->qok == 19 && !s->wrong, "two frames in flight"); teardown(); hook_close(F);
    printf("7. finding a real epoll entry\n"); int ep = epoll_create1(0), ev = eventfd(0, 0); struct epoll_event e = {.events = EPOLLIN | EPOLLPRI, .data.u64 = 0x2f}, g; memset(&g, 0, sizeof(g)); epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e); int fe = av1_find_epoll(ev, &g);
    CHECK(fe == ep && g.data.u64 == 0x2f && (g.events & (EPOLLIN | EPOLLPRI)) == (EPOLLIN | EPOLLPRI), "epoll %d, events 0x%x, data 0x%llx", fe, g.events, (unsigned long long)g.data.u64);
    p_create = (pfn_slpd_create_l)st_create; p_pk_create = st_create; p_pk_import = st_import; p_pk_release = st_release; p_pk_unpack = st_unpack; p_pk_rgba_export = st_export; g_fc_armed = 1;
    printf("8. AV1 with packed colour\n"); F = hook_open("/dev/video22", O_RDWR | O_NONBLOCK); setup(1); packed(3, 4, 768, 3072, 4608); s = of(F);
    CHECK(s->qok == 1 && !s->wrong && s->chip == V4L2_PIX_FMT_AV1 && last_bytes == 300000 - 32 && g_pk.cur.mode == 4, "first frame: marker read, not sent to the decoder (%u bytes)", last_bytes);
    CHECK(colour(), "picture rebuilt as 4:4:4 Foveated, 768x3072 in 768x4608"); for (int k = 0; k < 64; ++k) packed(k % NB, 4, 768, 3072, 4608); CHECK(s->qok == 65 && last_bytes == 299968, "64 more frames");
    packed(1, 3, 768, 3072, 6144); CHECK(g_pk.cur.mode == 3 && g_pk.cur.hp == 6144, "switch to 4:4:4 while streaming"); frame(2, 1); queue(2); CHECK(g_pk.cur.mode == -1 && last_bytes == 300000, "and to plain 4:2:0"); packed(4, 4, 768, 3072, 6144); CHECK(g_pk.cur.mode == -1, "a wrong layout is not used");
    teardown(); setup(1); packed(0, 4, 768, 3072, 4608); s = of(F); CHECK(s->q == 1 && s->qok == 1 && g_pk.cur.mode == 4 && colour(), "again after vrlink sets the decoder up again"); teardown(); hook_close(F); CHECK(g_pk.fd == -1, "closed");
    printf("9. the same, decoder opened before the layer was loaded\n"); F = stub_open("/dev/video22", O_RDWR | O_NONBLOCK); setup(0); track(F, "/dev/video22"); emu_adopt_existing(F); packed(5, 4, 768, 3072, 4608); s = of(F);
    CHECK(s->qok == 1 && last_bytes == 299968 && g_own_fd == -1 && g_pk.cur.mode == 4 && colour(), "switched and rebuilt"); int ok = 1; for (int k = 0; k < 64; ++k) { g_pk.cur.mode = -1; packed(k % NB, 4, 768, 3072, 4608); ok &= g_pk.cur.mode == 4 && last_bytes == 299968; } CHECK(ok && s->qok == 65, "marker seen in every buffer"); teardown(); hook_close(F);
    printf("10. colour off and on 20 times in one stream\n"); for (int i = 0; i < FC_PRE; ++i) if (g_pk.surf[i].ino) { pthread_mutex_lock(&g_pk_mu); pk_drop_locked(i); pthread_mutex_unlock(&g_pk_mu); }
    p_pk_import = ti_import; p_pk_release = ti_release; p_pk_unpack = ti_unpack; p_pk_rgba_export = ti_export; F = hook_open("/dev/video22", O_RDWR | O_NONBLOCK); setup(1); CHECK(toggles(20), "every picture rebuilt into its own image, every time");
    teardown(); hook_close(F); CHECK(ti_live == 0, "no images left when the decoder closes (%d)", ti_live);
    unlink("/tmp/slp_decode"); printf("RESULT: %s\n", fails ? "FAIL" : "PASS"); return fails;
}
