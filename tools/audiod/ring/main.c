/* Passive direction display for LibreEcho's 12-pixel ring. */
#define _POSIX_C_SOURCE 200809L
#include "../ring.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

enum { PIXELS = 12, TICK_MS = 48, STALE_MS = 250, WAKE_MS = 1600 };
static volatile sig_atomic_t done;

static void stop(int sig)
{
    (void)sig;
    done = 1;
}

typedef struct {
    struct sockaddr_un led;
    char owner[32];
    int offset, sign, active, verbose;
    int shown_count, shown_wake;
    RingUpdate latest;
    int wake_angle;
    int64_t wake_ms;
} Display;

static int bind_private(const char *path)
{
    struct sockaddr_un a = {.sun_family=AF_UNIX};
    if (strlen(path) >= sizeof(a.sun_path)) { errno = ENAMETOOLONG; return -1; }
    strcpy(a.sun_path,path);
    char *slash = strrchr(a.sun_path,'/');
    if (!slash || slash == a.sun_path || !slash[1]) { errno = EINVAL; return -1; }
    *slash = 0;
    struct stat dir;
    if (lstat(a.sun_path,&dir)) return -1;
    if (!S_ISDIR(dir.st_mode) || dir.st_uid != geteuid() || (dir.st_mode & 077)) {
        errno = EACCES;
        return -1;
    }
    *slash = '/';
    int fd = socket(AF_UNIX,SOCK_DGRAM,0);
    if (fd < 0) return -1;
    if (fcntl(fd,F_SETFL,O_NONBLOCK) || bind(fd,(struct sockaddr *)&a,sizeof(a))) {
        close(fd);
        return -1;
    }
    return fd;
}

/* A bounded local RPC. Keep partial or late replies out of the next frame. */
static int rpc(const Display *d, const char *cmd, const char *args, char out[8192])
{
    char line[384];
    int len = snprintf(line,sizeof(line),"{\"v\":1,\"id\":1,\"cmd\":\"%s\",\"args\":%s}\n",
                       cmd,args);
    if (len < 0 || (size_t)len >= sizeof(line)) return 0;
    int fd = socket(AF_UNIX,SOCK_STREAM,0);
    if (fd < 0) return 0;
    int ok = 0;
    if (fcntl(fd,F_SETFL,O_NONBLOCK) ||
        connect(fd,(const struct sockaddr *)&d->led,sizeof(d->led)) ||
        write(fd,line,len) != len) goto finish;
    size_t used = 0;
    int64_t deadline = ring_now()+30;
    while (used < 8191) {
        struct pollfd f = {.fd=fd,.events=POLLIN};
        int left = (int)(deadline-ring_now());
        if (left <= 0 || poll(&f,1,left) != 1 || !(f.revents & POLLIN)) break;
        ssize_t got = read(fd,out+used,8191-used);
        if (got <= 0) break;
        used += (size_t)got;
        out[used] = 0;
        if (strchr(out,'\n')) {
            ok = strchr(out,'\n') == out+used-1 && strstr(out,"\"ok\":true,") != NULL;
            break;
        }
    }
finish:
    close(fd);
    return ok;
}

/* Match the compact v1 status produced by ledd. Never take the ring away
 * from a system pattern, the volume meter, sleep lights or music. */
static int available(const Display *d, const char *s)
{
    char ours[72];
    snprintf(ours,sizeof(ours),"\"visualizer_owner\":\"%s\"",d->owner);
    if (!strstr(s,"\"visualizer_enabled\":true") ||
        !strstr(s,"\"listening_direction\":true") ||
        !strstr(s,"\"pattern_active\":false") ||
        !strstr(s,"\"meter_active\":false") ||
        !strstr(s,"\"animation_active\":false") ||
        strstr(s,"\"startup_animation_active\":true") ||
        strstr(s,"\"active\":true") || strstr(s,"\"asleep\":true") ||
        !(strstr(s,"\"visualizer_active\":false") || strstr(s,ours))) return 0;
    const char *field = strstr(s,"\"brightness\":");
    int limit = field ? atoi(field+13) : 0;
    const char *profile = strstr(s,"\"listening\":{");
    if (profile && (field = strstr(profile,"\"brightness\":"))) {
        int listening = atoi(field+13);
        if (listening < limit) limit = listening;
    }
    return limit > 0 && limit <= 100 ? limit : 0;
}

static void release(Display *d)
{
    if (!d->active) return;
    char args[128], out[8192];
    snprintf(args,sizeof(args),"{\"action\":\"stop\",\"owner\":\"%s\"}",d->owner);
    rpc(d,"visualizer",args,out);
    d->active = 0;
    if (d->verbose) fprintf(stderr,"ring released\n");
}

/* Pixel 10/11 straddle the front. Interpolate across that seam and take
 * the maximum so nearby tracks cannot add up to a false wake highlight. */
static void mark(const Display *d, int levels[PIXELS], int direction, int peak)
{
    /* Keep the peak bright even halfway between two pixels. */
    int nearest = abs((direction-d->offset+360)%30-15);
    for (int i = 0; i < PIXELS; ++i) {
        int center = (d->offset+d->sign*(30*i+45)+1080)%360;
        int delta = abs(direction-center);
        if (delta > 180) delta = 360-delta;
        if (delta >= 30) continue;
        int value = peak*(30-delta)/(30-nearest);
        if (value > levels[i]) levels[i] = value;
    }
}

static void render(Display *d, int64_t now)
{
    int64_t age = now-d->wake_ms;
    if (age >= WAKE_MS) d->wake_angle = NO_WAKE;
    int awake = d->wake_angle != NO_WAKE && age >= 0;
    if (d->latest.count < 0 || now-d->latest.sent_ms > STALE_MS) {
        d->wake_angle = NO_WAKE;
        release(d);
        return;
    }
    if (!d->latest.count && !awake) {
        release(d);
        return;
    }
    /* ledd treats abrupt spectrum changes as musical beats. Start a
     * fresh frame on a change of scene to prevent a stray flash across
     * the ring when a source appears or the wake highlight changes. */
    if (d->active && (d->shown_count != d->latest.count || d->shown_wake != d->wake_angle))
        release(d);
    char out[8192], args[200], hex[2*PIXELS+1];
    int cap = rpc(d,"status","{}",out) ? available(d,out) : 0;
    if (!cap) {
        d->wake_angle = NO_WAKE;
        release(d);
        return;
    }
    int levels[PIXELS] = {0}, brightness = 46;
    for (int j = 0; j < d->latest.count; ++j)
        mark(d,levels,d->latest.angle[j],awake ? 75 : 195);
    if (awake) {
        /* Two bright pulses at the original wake bearing, even when no
         * track existed. A wake with no bearing gets a diffuse cue. */
        if (d->wake_angle == NO_BEARING) {
            for (int i = 0; i < PIXELS; ++i) levels[i] = 90;
        } else mark(d,levels,d->wake_angle,255);
        brightness = age < 800 ? 100-55*age/800 : 100-55*(age-800)/800;
    }
    brightness = (brightness*cap+99)/100;
    for (int i = 0; i < PIXELS; ++i) snprintf(hex+2*i,3,"%02x",levels[i]);
    snprintf(args,sizeof(args),"{\"action\":\"frame\",\"owner\":\"%s\","
             "\"brightness\":%d,\"levels\":\"%s\"}",d->owner,brightness,hex);
    d->active = 1;
    d->shown_count = d->latest.count;
    d->shown_wake = d->wake_angle;
    if (rpc(d,"visualizer",args,out) && strstr(out,"\"visualizer_active\":true")) {
        if (d->verbose)
            fprintf(stderr,"sources=%d wake=%d levels=%s brightness=%d\n",
                    d->latest.count,awake ? d->wake_angle : NO_WAKE,hex,brightness);
    } else release(d);
}

static void receive(Display *d, int fd)
{
    /* Drain to the newest snapshot without losing a wake in the middle. */
    for (int n = 0; n < 32; ++n) {
        unsigned char buf[sizeof(RingUpdate)+1];
        ssize_t size = recv(fd,buf,sizeof(buf),0);
        if (size < 0) break;
        if (size != sizeof(RingUpdate)) continue;
        RingUpdate p;
        memcpy(&p,buf,sizeof(p));
        int64_t now = ring_now();
        if (p.version != RING_V1 || p.reserved || p.count < RING_END || p.count > SOURCES ||
            p.wake < NO_BEARING || p.wake >= 360 || p.sent_ms > now ||
            p.sent_ms < now-STALE_MS || p.sent_ms < d->latest.sent_ms) continue;
        int valid = 1;
        for (int j = 0; j < p.count; ++j)
            if (p.angle[j] < 0 || p.angle[j] >= 360) valid = 0;
        if (!valid) continue;
        if (p.count == RING_END || p.sent_ms-d->latest.sent_ms > STALE_MS)
            d->wake_angle = NO_WAKE;
        d->latest = p;
        if (p.count == RING_END) release(d);
        else if (p.wake != NO_WAKE) {
            d->wake_angle = p.wake;
            d->wake_ms = p.sent_ms;
        }
    }
}

int main(int argc, char **argv)
{
    Display d = {.sign=1,.wake_angle=NO_WAKE,.latest.count=RING_END};
    const char *path = NULL, *led = "/run/libreecho/led.sock";
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i],"--reverse")) d.sign = -1;
        else if (!strcmp(argv[i],"--verbose")) d.verbose = 1;
        else if (i+1 == argc) goto usage;
        else if (!strcmp(argv[i],"--socket")) path = argv[++i];
        else if (!strcmp(argv[i],"--led")) led = argv[++i];
        else if (!strcmp(argv[i],"--offset")) {
            char *end;
            long value = strtol(argv[++i],&end,10);
            if (!*argv[i] || *end || value < -359 || value > 359) goto usage;
            d.offset = (int)value;
        } else goto usage;
    }
    if (!path || !*led || strlen(led) >= sizeof(d.led.sun_path)) goto usage;
    d.led.sun_family = AF_UNIX;
    strcpy(d.led.sun_path,led);
    snprintf(d.owner,sizeof(d.owner),"audiod-ring-%ld",(long)getpid());
    signal(SIGPIPE,SIG_IGN);
    signal(SIGINT,stop);
    signal(SIGTERM,stop);
    umask(077);
    int fd = bind_private(path);
    if (fd < 0) { perror("ringd socket"); return 1; }
    int64_t next = ring_now();
    while (!done) {
        int64_t now = ring_now();
        if (now >= next) {
            render(&d,now);
            next = now+TICK_MS;
        }
        struct pollfd f = {.fd=fd,.events=POLLIN};
        int wait = (int)(next-ring_now());
        if (poll(&f,1,wait > 0 ? wait : 0) < 0 && errno != EINTR) break;
        if (f.revents & POLLIN) receive(&d,fd);
    }
    release(&d);
    close(fd);
    unlink(path);
    return 0;
usage:
    fputs("usage: ringd --socket PRIVATE_DIR/ring.sock [--led PATH] "
          "[--offset DEGREES] [--reverse] [--verbose]\n",stderr);
    return 2;
}
