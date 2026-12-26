/* miniclock: minimal clone of `tty-clock -b -c -C7` (Linux x86_64, no libc).
 * Build:
 *   gcc -Oz -s -static -nostdlib -ffreestanding -fno-stack-protector \
 *       -fno-asynchronous-unwind-tables -fno-pie -no-pie -Wl,-e,_start -Wl,-N \
 *       -Wl,--build-id=none -o miniclock miniclock.c
 *   objcopy --strip-section-headers miniclock
 */
#define RD 0
#define WR 1
#define OPEN 2
#define CLOSE 3
#define IOCTL 16
#define NANOSLEEP 35
#define GETTIME 228
#define EXIT 231

#define TCGETS 0x5401
#define TCSETS 0x5402
#define WINSZ 0x5413

struct termios { unsigned iflg, oflg, cflg, lflg; unsigned char line, cc[32]; unsigned ispd, ospd; };
struct winsize { unsigned short row, col, xp, yp; };
struct timespec { long s, ns; };

static long sys(long n, long a, long b, long c, long d)
{
    long r;
    register long r10 __asm__("r10") = d;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10)
                     : "rcx", "r11", "memory");
    return r;
}
#define PUT(s) sys(WR, 1, (long)(s), sizeof(s) - 1, 0)

/* 5 rows x 6 columns per digit (tty-clock's 3x5 block font) */
static const unsigned char glyph[50] = {
    0x3f,0x33,0x33,0x33,0x3f, 0x30,0x30,0x30,0x30,0x30,
    0x3f,0x30,0x3f,0x03,0x3f, 0x3f,0x30,0x3f,0x30,0x3f,
    0x33,0x33,0x3f,0x30,0x30, 0x3f,0x03,0x3f,0x30,0x3f,
    0x3f,0x03,0x3f,0x33,0x3f, 0x3f,0x30,0x30,0x30,0x30,
    0x3f,0x33,0x3f,0x33,0x3f, 0x3f,0x33,0x3f,0x30,0x3f,
};
static struct termios orig;
static int have_term;
static char buf[4096], *op, date[12];

static void w(const char *s) { while (*s) *op++ = *s++; }
static void dec(unsigned v)
{
    char t[12], *q = t + 12;
    *--q = 0;
    do { *--q = '0' + v % 10; v /= 10; } while (v);
    w(q);
}
static unsigned be32(const unsigned char *b)
{
    return ((unsigned)b[0] << 24) | ((unsigned)b[1] << 16) | ((unsigned)b[2] << 8) | b[3];
}

/* Current UTC offset from TZif v1 block of $TZ or /etc/localtime */
static int tz(long now, int *off, long *next, char **env)
{
    char path[128] = "/etc/localtime";
    if (env)
        for (; *env; env++)
            if ((*env)[0] == 'T' && (*env)[1] == 'Z' && (*env)[2] == '=') {
                const char *v = *env + 3;
                const char *pre = "/usr/share/zoneinfo/";
                unsigned i = 0;
                if (!*v) goto utc;
                if (*v != '/') while (*pre) path[i++] = *pre++;
                while (*v && i < sizeof(path) - 1) path[i++] = *v++;
                path[i] = 0;
                break;
            }
    int fd = (int)sys(OPEN, (long)path, 0, 0, 0);
    if (fd < 0) goto utc;
    unsigned char b[4096];
    long n = sys(RD, fd, (long)b, sizeof(b), 0);
    sys(CLOSE, fd, 0, 0, 0);
    if (n < 44 || be32(b) != 0x545A6966u) goto utc;
    unsigned T = be32(b + 32), K = be32(b + 36);
    unsigned tpos = 44, ipos = tpos + 4 * T, kpos = ipos + T;
    if (!K || kpos + 6 * K + 8 * be32(b + 28) + be32(b + 20) + be32(b + 24) > (unsigned)n)
        goto utc;
    int res = (int)be32(b + kpos);
    *next = 0x7fffffffL;
    for (unsigned i = 0; i < T; i++) {
        long t = (int)be32(b + tpos + 4 * i);
        if (t <= now) {
            unsigned k = b[ipos + i];
            if (k < K) res = (int)be32(b + kpos + 6 * k);
        } else { *next = t; break; }
    }
    *off = res;
    return 1;
utc:
    *off = 0;
    *next = 0x7fffffffL;
    return 1;
}

__attribute__((used)) static void run(char **env)
{
    struct winsize ws;
    struct timespec ts;
    int rows = 24, cols = 80, lr = -1, lc = -1, off = 0;
    long next = 0;
    char c;

    if (sys(IOCTL, 0, TCGETS, (long)&orig, 0) == 0) {
        struct termios raw = orig;
        raw.lflg &= ~11u;                /* ICANON | ECHO | ISIG */
        raw.cc[6] = raw.cc[5] = 0;       /* VMIN = VTIME = 0 */
        if (sys(IOCTL, 0, TCSETS, (long)&raw, 0) == 0) have_term = 1;
    }
    PUT("\x1b[?1049h\x1b[?25l");

    for (;;) {
        sys(GETTIME, 0, (long)&ts, 0, 0);
        long now = ts.s;
        if (now >= next) tz(now, &off, &next, env);
        long loc = now + off, days = loc / 86400, sod = loc % 86400;
        if (sod < 0) { sod += 86400; days--; }
        long long d = days + 719468;
        long long era = (d >= 0 ? d : d - 146096) / 146097;
        unsigned doe = (unsigned)(d - era * 146097);
        unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        unsigned y = (unsigned)((long long)yoe + era * 400);
        unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        unsigned mp = (5 * doy + 2) / 153;
        unsigned dd = doy - (153 * mp + 2) / 5 + 1;
        unsigned m = mp + (mp < 10 ? 3 : -9);
        y += (m <= 2);
        unsigned h = (unsigned)(sod / 3600), mi = (unsigned)(sod / 60 % 60);
        int dig[4] = { (int)(h / 10), (int)(h % 10), (int)(mi / 10), (int)(mi % 10) };
        op = date;
        dec(y); *op++ = '-'; dec(m); *op++ = '-'; dec(dd); *op = 0;

        if (sys(IOCTL, 1, WINSZ, (long)&ws, 0) == 0 && ws.col && ws.row) {
            rows = ws.row; cols = ws.col;
        }
        op = buf;
        if (rows != lr || cols != lc) { w("\x1b[H\x1b[2J"); lr = rows; lc = cols; }
        int fr = rows / 2 - 3, fc = cols / 2 - 17;
        int dr = fr + 7, dc = cols / 2 - 5;
        if (fr < 0) fr = 0;
        if (fc < 0) fc = 0;
        if (dr < 0) dr = 0;
        if (dc < 0) dc = 0;

        w("\x1b[0;5m");
        const int pos[4] = { 0, 7, 19, 26 };
        for (int r = 0; r < 5; r++) {
            w("\x1b["); dec(fr + r + 2); w(";"); dec(fc + 2); w("H");
            unsigned long long mask = (r == 1 || r == 3) ? 3ULL << 15 : 0;
            for (int i = 0; i < 4; i++) mask |= (unsigned)glyph[dig[i] * 5 + r] << pos[i];
            int on = -1;
            for (int x = 0; x <= 35; x++) {
                int bit = x < 35 && (mask >> x & 1);
                if (bit != on) { w(bit ? "\x1b[47m" : "\x1b[49m"); on = bit; }
                if (x < 35) *op++ = ' ';
            }
        }
        w("\x1b[0;1m\x1b[37m\x1b["); dec(dr + 1); w(";"); dec(dc + 1); w("H");
        w(date); w("\x1b[0m");
        sys(WR, 1, (long)buf, (long)(op - buf), 0);

        long ns = 1000000000L - ts.ns + 2000000L;
        struct timespec sl = { ns / 1000000000L, ns % 1000000000L };
        sys(NANOSLEEP, (long)&sl, 0, 0, 0);
        if (sys(RD, 0, (long)&c, 1, 0) > 0 && (c == 'q' || c == 'Q' || c == 3 || c == 27))
            break;
    }
    if (have_term) {
        PUT("\x1b[0m\x1b[?25h\x1b[?1049l");
        sys(IOCTL, 0, TCSETS, (long)&orig, 0);
    }
    sys(EXIT, 0, 0, 0, 0);
}

/* Read envp straight off the initial kernel stack (before any prologue) */
__attribute__((naked)) void _start(void)
{
    __asm__("mov (%rsp),%rdi\n\t"
            "lea 16(%rsp,%rdi,8),%rdi\n\t"
            "jmp run\n\t");
}
