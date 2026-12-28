// v7.38 AV1 streams (2026-12-28). RuBi on the PC can send AV1 instead of HEVC. vrlink sets the decoder up for HEVC and
// never looks at the data. The driver (iris) tells the chip the codec only once, when a session's first buffers are made
// (iris_vb2_queue_setup -> session_open), so S_FMT on vrlink's session would be accepted and then decode nothing. So when
// the first frame turns out to be AV1:
//   open a second session, set it up for AV1 the way vrlink set up its own (controls, event, buffers, streaming),
//   map its stream buffers at the very addresses vrlink uses, and dup3() it over vrlink's fd number.
// vrlink carries on with the same fd, addresses and epoll entry. Until the mappings move, vrlink's own session is untouched,
// so a failure just leaves things as they were (no picture, but no crash) and the log says why.
#include <sys/stat.h>
#ifndef V4L2_PIX_FMT_AV1
#define V4L2_PIX_FMT_AV1 v4l2_fourcc('A', 'V', '0', '1')
#endif
#define AV1_KEEP (2u << 20)     // carried over from buffers that are being filled right now: frames are far smaller
static int g_av1_fd = -1;       // decoder fd whose session was replaced
static uint32_t g_av1_fourcc;   // what that session decodes
static const char *g_av1_mapname;                   // tests only; otherwise the decoder's own path
static pthread_mutex_t g_av1_mu = PTHREAD_MUTEX_INITIALIZER;   // vrlink queues frames from two threads

typedef struct { uint8_t *addr; size_t len; int idx; } av1_map;   // idx: stream buffer number

static int av1_index(uint64_t off)
{
    for (uint32_t i = 0; i < g_cand.out_count && i < EMU_NBUF; ++i) if (g_cand.out_off[i] == off) return (int)i;
    return -1;
}

// vrlink's mappings of the stream buffers. Seen as they were made: the hook knows which is which. Made before the layer was
// loaded (adopted): /proc/self/maps lists them, but always with offset 0 (vb2_mmap clears vm_pgoff), so it can't tell which
// buffer is which. The layer's own mappings can: a tag written through ours into the unused end of each buffer shows up
// in vrlink's mapping of the same buffer. Our own must still be there (before own_unmap).
static void *g_own_map[EMU_NBUF];
static size_t g_own_len[EMU_NBUF];
static int av1_find_maps(av1_map *m, int max, int adopted)
{
    int n = 0;
    if (!adopted) {
        for (int k = 0; k < EMU_NBUF && n < max; ++k) {
            if (!g_cand.maps[k].addr) continue;
            const int i = av1_index(g_cand.maps[k].off);
            if (i >= 0) { m[n].addr = g_cand.maps[k].addr; m[n].len = g_cand.maps[k].len; m[n].idx = i; n++; }
        }
        return n;
    }
#define AV1_TAG(i) (0x53315641a5c30000ull + (uint64_t)(i))
#define AV1_TAG_AT(p, len) ((volatile uint64_t *)((uint8_t *)(p) + (((len) & ~(size_t)4095) - 64)))
    for (uint32_t i = 0; i < g_cand.out_count && i < EMU_NBUF; ++i)
        if (g_own_map[i] && g_own_len[i] >= 8192) *AV1_TAG_AT(g_own_map[i], g_own_len[i]) = AV1_TAG(i);
    __sync_synchronize();
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512];
    while (n < max && fgets(line, sizeof(line), f)) {
        unsigned long long a = 0, b = 0;
        const char *p = parse_num(line, 16, &a);
        if (!p || *p != '-' || !(p = parse_num(p + 1, 16, &b)) || p[0] != ' ') continue;
        const char *perm = p + 1;
        if (strlen(perm) < 6 || perm[0] != 'r' || perm[1] != 'w' || perm[3] != 's') continue;
        const char *path = strchr(line, '/');
        const size_t want = strlen(g_av1_mapname ? g_av1_mapname : g_decoder_path);
        if (!path || strncmp(path, g_av1_mapname ? g_av1_mapname : g_decoder_path, want) || (path[want] != '\n' && path[want] != ' ')) continue;
        uint8_t *addr = (uint8_t *)(uintptr_t)a;
        const size_t len = (size_t)(b - a);
        int ours = 0;
        for (int i = 0; i < EMU_NBUF; ++i) ours |= (void *)addr == g_own_map[i];
        if (ours || len < 8192) continue;
        for (uint32_t i = 0; i < g_cand.out_count && i < EMU_NBUF; ++i) {
            if (!g_own_map[i] || ((g_own_len[i] + 4095) & ~(size_t)4095) != len) continue;
            if (*AV1_TAG_AT(addr, g_own_len[i]) != AV1_TAG(i)) continue;
            m[n].addr = addr; m[n].len = len; m[n].idx = (int)i;
            n++;
            break;
        }
    }
    fclose(f);
    return n;
}

static int av1_data(const uint8_t *p, uint32_t n)
{
    // temporal delimiter (12 00), or a sequence header with a size field (0a) right away. HEVC starts 00 00.
    return n > 8 && ((p[0] == 0x12 && p[1] == 0x00) || p[0] == 0x0a);
}

static const uint8_t *av1_cand_frame(void *arg, uint32_t *bytes)
{
    const struct v4l2_buffer *b = arg;
    if (!b || b->type != V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE || !b->m.planes || !b->length || b->index >= EMU_NBUF) return NULL;
    *bytes = b->m.planes[0].bytesused;
    for (int k = 0; k < EMU_NBUF; ++k)
        if (g_cand.maps[k].addr && g_cand.maps[k].off == g_cand.out_off[b->index]) return g_cand.maps[k].addr;
    return NULL;
}

// Settings vrlink changed on its session (anything that differs from the driver's default), repeated on the new one.
static int av1_copy_controls(int from, int to)
{
    int n = 0;
    struct v4l2_queryctrl q;
    memset(&q, 0, sizeof(q));
    q.id = V4L2_CTRL_FLAG_NEXT_CTRL;
    for (int guard = 0; guard < 300 && real_ioctl(from, VIDIOC_QUERYCTRL, &q) == 0; ++guard) {
        const uint32_t id = q.id;
        const int skip = q.type == V4L2_CTRL_TYPE_CTRL_CLASS || q.type == V4L2_CTRL_TYPE_BUTTON ||
                         (q.flags & (V4L2_CTRL_FLAG_DISABLED | V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_VOLATILE | V4L2_CTRL_FLAG_WRITE_ONLY));
        struct v4l2_control c = {.id = id};
        if (!skip && real_ioctl(from, VIDIOC_G_CTRL, &c) == 0 && c.value != q.default_value) {
            const int32_t v = c.value;
            const int r = real_ioctl(to, VIDIOC_S_CTRL, &c);
            slog("AV1: control %.32s (0x%x) = %d%s", (const char *)q.name, id, v, r == 0 ? "" : ": not taken by the new session");
            n += r == 0;
        }
        memset(&q, 0, sizeof(q));
        q.id = id | V4L2_CTRL_FLAG_NEXT_CTRL;
    }
    return n;
}

// The epoll set the decoder fd is in. Returns the epoll fd or -1.
static int av1_find_epoll(int fd, struct epoll_event *ev)
{
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    struct dirent *e;
    int found = -1;
    while (found < 0 && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[80], t[64], line[256];
        snprintf(p, sizeof(p), "/proc/self/fd/%.40s", e->d_name);
        ssize_t n = readlink(p, t, sizeof(t) - 1);
        if (n <= 0) continue;
        t[n] = 0;
        if (strcmp(t, "anon_inode:[eventpoll]") != 0) continue;
        snprintf(p, sizeof(p), "/proc/self/fdinfo/%.40s", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        while (fgets(line, sizeof(line), f)) {
            unsigned long long tfd = 0, evs = 0, data = 0, ep = 0;
            const char *q;
            if (strncmp(line, "tfd:", 4) != 0 || !(q = parse_num(line + 4, 10, &tfd)) || (int)tfd != fd) continue;
            q = strstr(q, "events:");
            if (!q || !(q = parse_num(q + 7, 16, &evs)) || !(q = strstr(q, "data:")) || !parse_num(q + 5, 16, &data)) continue;
            if (!parse_num(e->d_name, 10, &ep)) continue;
            ev->events = (uint32_t)evs; ev->data.u64 = data;
            found = (int)ep;
            break;
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

// Replace the session behind `fd` with a fresh one for `fourcc`. 0 = done, -1 = nothing changed.
static int av1_swap(int fd, uint32_t fourcc, const struct v4l2_buffer *cur, uint32_t bytes, char *err, size_t en)
{
    const uint32_t count = g_cand.out_count;
    uint32_t type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    uint64_t off[EMU_NBUF];
    const int adopted = fd == g_own_fd;
    av1_map m[64];
    const int nm = av1_find_maps(m, 64, adopted);
    if (adopted) own_unmap();                            // our own extra mappings
    if (!nm || !count || count > EMU_NBUF) { snprintf(err, en, "stream buffers not found (%d mappings, %u buffers)", nm, count); return -1; }
    uint32_t seen = 0;                                   // every buffer exactly once, or hands off
    int twice = 0;
    for (int k = 0; k < nm; ++k) { twice |= (seen >> m[k].idx) & 1; seen |= 1u << m[k].idx; }
    if (twice || seen != (count >= 32 ? ~0u : (1u << count) - 1)) {
        snprintf(err, en, "stream buffers unclear (%d mappings for %u buffers, mask 0x%x%s)", nm, count, seen, twice ? ", some twice" : "");
        return -1;
    }

    const int fl = real_fcntl(fd, F_GETFL), fdfl = real_fcntl(fd, F_GETFD);
    const int nfd = real_open(g_decoder_path, (fl < 0 ? O_RDWR : (fl & (O_ACCMODE | O_NONBLOCK))) | O_CLOEXEC);
    if (nfd < 0) { snprintf(err, en, "opening a second session: %s", strerror(errno)); return -1; }
#define AV1_FAIL(...) do { snprintf(err, en, __VA_ARGS__); real_close(nfd); return -1; } while (0)

    struct v4l2_event_subscription sub;
    memset(&sub, 0, sizeof(sub));
    sub.type = V4L2_EVENT_SOURCE_CHANGE;
    if (real_ioctl(nfd, VIDIOC_SUBSCRIBE_EVENT, &sub) != 0) AV1_FAIL("SUBSCRIBE_EVENT: %s", strerror(errno));
    struct v4l2_format f;
    memset(&f, 0, sizeof(f));
    f.type = type;
    if (real_ioctl(fd, VIDIOC_G_FMT, &f) != 0) AV1_FAIL("G_FMT: %s", strerror(errno));
    f.fmt.pix_mp.pixelformat = fourcc;
    f.fmt.pix_mp.num_planes = 1;
    if (real_ioctl(nfd, VIDIOC_S_FMT, &f) != 0) AV1_FAIL("S_FMT: %s", strerror(errno));
    if (f.fmt.pix_mp.pixelformat != fourcc) AV1_FAIL("the decoder doesn't take this codec");
    const int nc = av1_copy_controls(fd, nfd);
    struct v4l2_requestbuffers rb;
    memset(&rb, 0, sizeof(rb));
    rb.count = count; rb.type = type; rb.memory = V4L2_MEMORY_MMAP;
    if (real_ioctl(nfd, VIDIOC_REQBUFS, &rb) != 0) AV1_FAIL("REQBUFS: %s", strerror(errno));
    if (rb.count < count) AV1_FAIL("only %u of %u stream buffers", rb.count, count);
    for (uint32_t i = 0; i < count; ++i) {
        struct v4l2_buffer b;
        struct v4l2_plane pl[VIDEO_MAX_PLANES];
        memset(&b, 0, sizeof(b));
        memset(pl, 0, sizeof(pl));
        b.type = type; b.memory = V4L2_MEMORY_MMAP; b.index = i; b.m.planes = pl; b.length = VIDEO_MAX_PLANES;
        if (real_ioctl(nfd, VIDIOC_QUERYBUF, &b) != 0) AV1_FAIL("QUERYBUF %u: %s", i, strerror(errno));
        off[i] = pl[0].m.mem_offset;
        for (int k = 0; k < nm; ++k)
            if (m[k].idx == (int)i && m[k].len > (((size_t)pl[0].length + 4095) & ~(size_t)4095))
                AV1_FAIL("stream buffer %u is smaller (%u < %zu)", i, pl[0].length, m[k].len);
    }
    if (g_cand.out_streaming && real_ioctl(nfd, VIDIOC_STREAMON, &type) != 0) AV1_FAIL("STREAMON: %s", strerror(errno));

    // Contents: all of this frame, and whatever another thread has put into other buffers (fresh ones are all zero).
    for (int k = 0; k < nm; ++k) {
        size_t n = 0;
        if (m[k].idx == (int)cur->index) n = bytes < m[k].len ? bytes : m[k].len;
        else {
            uint64_t head[8];
            memcpy(head, m[k].addr, sizeof(head));
            for (int j = 0; j < 8; ++j) if (head[j]) n = m[k].len < AV1_KEEP ? m[k].len : AV1_KEEP;
        }
        if (!n) continue;
        void *p = real_mmap(NULL, m[k].len, PROT_READ | PROT_WRITE, MAP_SHARED, nfd, (off_t)off[m[k].idx]);
        if (p == MAP_FAILED) AV1_FAIL("mapping stream buffer %d: %s", m[k].idx, strerror(errno));
        memcpy(p, m[k].addr, n);
        real_munmap(p, m[k].len);
    }
    // From here vrlink's view moves over.
    for (int k = 0; k < nm; ++k) {
        if (real_mmap(m[k].addr, m[k].len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, nfd, (off_t)off[m[k].idx]) != MAP_FAILED) continue;
        const int e = errno;
        for (int j = 0; j < k; ++j)
            real_mmap(m[j].addr, m[j].len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, (off_t)g_cand.out_off[m[j].idx]);
        AV1_FAIL("moving stream buffer %d: %s", m[k].idx, strerror(e));
    }
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    const int ep = av1_find_epoll(fd, &ev);
    if (ep >= 0) real_epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
    int r;
    do r = dup3(nfd, fd, fdfl >= 0 && (fdfl & FD_CLOEXEC) ? O_CLOEXEC : 0); while (r < 0 && (errno == EBUSY || errno == EINTR));
    if (r < 0) {
        const int e = errno;
        for (int j = 0; j < nm; ++j)
            real_mmap(m[j].addr, m[j].len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, (off_t)g_cand.out_off[m[j].idx]);
        if (ep >= 0) real_epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev);
        AV1_FAIL("dup3: %s", strerror(e));
    }
    real_close(nfd);
#undef AV1_FAIL
    if (ep >= 0 && real_epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev) != 0) slog("AV1: epoll %d did not take the decoder back: %s", ep, strerror(errno));
    for (int k = 0; k < EMU_NBUF; ++k) {                 // the tables follow
        const int i = g_cand.maps[k].addr ? av1_index(g_cand.maps[k].off) : -1;
        if (i >= 0) g_cand.maps[k].off = off[i];
    }
    if (adopted) {                                       // vrlink's own mappings, now known: the colour marker is read there
        memset(g_cand.maps, 0, sizeof(g_cand.maps));
        for (int k = 0; k < nm && k < EMU_NBUF; ++k) {
            g_cand.maps[k].off = off[m[k].idx]; g_cand.maps[k].addr = m[k].addr; g_cand.maps[k].len = m[k].len;
        }
    }
    memcpy(g_cand.out_off, off, sizeof(off[0]) * count);
    int unmapped = 0;                                    // the driver's own view: each buffer mapped by someone
    for (uint32_t i = 0; i < count; ++i) {
        struct v4l2_buffer b;
        struct v4l2_plane pl[VIDEO_MAX_PLANES];
        memset(&b, 0, sizeof(b));
        memset(pl, 0, sizeof(pl));
        b.type = type; b.memory = V4L2_MEMORY_MMAP; b.index = i; b.m.planes = pl; b.length = VIDEO_MAX_PLANES;
        if (real_ioctl(fd, VIDIOC_QUERYBUF, &b) == 0 && !(b.flags & V4L2_BUF_FLAG_MAPPED)) unmapped++;
    }
    if (unmapped) slog("AV1: WARNING: the driver says %d of %u stream buffers are not mapped", unmapped, count);
    slog("AV1: new session: %ux%u, %u stream buffers, %d mapping(s) moved, %d control(s) repeated, epoll %d (events 0x%x)%s",
         f.fmt.pix_mp.width, f.fmt.pix_mp.height, count, nm, nc, ep, ev.events, adopted ? ", adopted" : "");
    return 0;
}

// First QBUF OUTPUT of a session: 1 = AV1, dealt with (or not possible, see the log); 0 = not AV1.
static int av1_take(int fd, void *arg)
{
    uint32_t bytes = 0;
    const uint8_t *p = av1_cand_frame(arg, &bytes);
    if (!p) return 0;
    const int av1 = av1_data(p, bytes);
    const uint32_t want = av1 ? V4L2_PIX_FMT_AV1 : V4L2_PIX_FMT_HEVC;
    // vrlink's own sessions are HEVC. One we made and vrlink set up again needs replacing either way: its S_FMT changed the
    // driver's idea of the codec, but not the chip's.
    if (!av1 && fd != g_av1_fd) return 0;
    const double t0 = mono_ms();
    char err[160] = "";
    if (av1_swap(fd, want, arg, bytes, err, sizeof(err)) == 0) {
        g_av1_fd = fd; g_av1_fourcc = want;
        slog("AV1: decoder fd %d now decodes %s; switched in %.1f ms (first frame %u bytes)", fd, av1 ? "AV1" : "HEVC", mono_ms() - t0, bytes);
    } else slog("AV1: could not switch decoder fd %d to %s: %s", fd, av1 ? "AV1" : "HEVC", err);
    return av1;
}
