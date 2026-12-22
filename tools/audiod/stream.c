#define _POSIX_C_SOURCE 200809L
#include "stream.h"
#include "capture.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

int stream_listen(const char *path)
{
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    size_t len = strlen(path);
    if (len >= sizeof(addr.sun_path)) { errno = ENAMETOOLONG; return -1; }
    memcpy(addr.sun_path,path,len+1);
    char *slash = strrchr(addr.sun_path,'/');
    if (!slash || slash == addr.sun_path || !slash[1]) { errno = EINVAL; return -1; }
    *slash = 0;
    struct stat dir;
    if (lstat(addr.sun_path,&dir)) return -1;
    if (!S_ISDIR(dir.st_mode) || dir.st_uid != geteuid() || (dir.st_mode & 077)) {
        errno = EACCES;
        return -1;
    }
    *slash = '/';
    int fd = socket(AF_UNIX,SOCK_STREAM,0);
    if (fd < 0) return -1;
    if (fcntl(fd,F_SETFD,FD_CLOEXEC) || bind(fd,(struct sockaddr *)&addr,sizeof(addr))) {
        close(fd);
        return -1; /* Never unlink a pre-existing socket. */
    }
    if (chmod(path,0600) || listen(fd,1)) {
        close(fd);
        unlink(path);
        return -1;
    }
    fprintf(stderr,"Listening on %s. Capture starts on a stream_sources request.\n",path);
    return fd;
}

/* Keep the binary stream opt-in. A stock mono client cannot decode it. */
static int handshake(int fd)
{
    static const char request[] = "{\"v\":1,\"id\":1,\"cmd\":\"stream_sources\",\"args\":{}}\n";
    char buf[sizeof(request)-1];
    struct pollfd p = {.fd=fd,.events=POLLIN};
    for (size_t n = 0; n < sizeof(buf);) {
        if (poll(&p,1,100) != 1) return 0;
        ssize_t got = read(fd,buf+n,sizeof(buf)-n);
        if (got <= 0 || memcmp(buf+n,request+n,got)) return 0;
        n += got;
    }
    return 1;
}

typedef struct {
    int fd;
    int64_t deadline;
    uint64_t sample;
    int ids[TRACKS];
    uint8_t raw[HOP*STRIDE];
} Output;

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000 + t.tv_nsec/1000000;
}

/* Allow a briefly descheduled reader to catch up. All writes for a hop
 * share a deadline. Never accumulate a queue of microphone audio. */
static int send_bytes(const Output *out, const void *data, size_t size)
{
    const uint8_t *p = data;
    while (size) {
        ssize_t n = write(out->fd,p,size);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int left = (int)(out->deadline-now_ms());
            struct pollfd peer = {.fd=out->fd,.events=POLLOUT};
            if (left <= 0 || poll(&peer,1,left) != 1 || !(peer.revents & POLLOUT)) return -1;
            continue;
        }
        if (n <= 0) return -1;
        p += n;
        size -= n;
    }
    return 0;
}

static int event(const Output *out, int id, const char *type)
{
    char line[128];
    int n = snprintf(line,sizeof(line),
        "{\"type\":\"%s\",\"sample\":%" PRIu64 ",\"id\":%d}\n",type,out->sample,id);
    if (n < 0 || (size_t)n >= sizeof(line)) return -1;
    return send_bytes(out,line,n);
}

/* A slot stays with one track until expiry. Only publish confirmed tracks.
 * A NULL frame retires all remaining IDs at the next sample boundary. */
static int changes(Output *out, const Frame *frame)
{
    out->deadline = now_ms()+HOP*1000/RATE;
    for (int s = 0; s < TRACKS; s++) {
        int id = frame && frame->bearing[s] >= 0 ? frame->id[s] : 0;
        if (id == out->ids[s]) continue;
        if (out->ids[s] && event(out,out->ids[s],"source_removed")) return -1;
        if (id && event(out,id,"source_added")) return -1;
        out->ids[s] = id;
    }
    return 0;
}

static int publish(Output *out, const Frame *frame, const Audio *audio)
{
    if (changes(out,frame)) return -1;
    char header[384];
    int n = snprintf(header,sizeof(header),
        "{\"type\":\"audio\",\"sample\":%" PRIu64 ",\"samples\":%d,"
        "\"raw_bytes\":%zu,\"sources\":[",out->sample,HOP,sizeof(out->raw));
    if (n < 0 || (size_t)n >= sizeof(header)) return -1;
    int count = 0;
    for (int s = 0; s < TRACKS; s++) {
        if (!out->ids[s]) continue;
        int len = snprintf(header+n,sizeof(header)-n,
            "%s{\"id\":%d,\"azimuth_deg\":%d}",count++ ? "," : "",
            out->ids[s],frame->bearing[s]*5);
        if (len < 0 || (size_t)len >= sizeof(header)-n) return -1;
        n += len;
    }
    if (sizeof(header)-n < 3) return -1;
    memcpy(header+n,"]}\n",3);
    if (send_bytes(out,header,n+3) || send_bytes(out,out->raw,sizeof(out->raw))) return -1;
    for (int s = 0; s < TRACKS; s++) {
        if (out->ids[s] && send_bytes(out,audio->source[s],sizeof(audio->source[s]))) return -1;
    }
    out->sample += HOP;
    return 0;
}

static void stream(int fd, Beam *beam, const char *binary, volatile sig_atomic_t *stop)
{
    Capture cap;
    if (!handshake(fd) || *stop || capture_start(&cap,binary)) return;
    uint8_t raw[HOP*STRIDE];
    Output out = {.fd=fd};
    int pending = 0, filled = 0;
    struct pollfd peer = {.fd=fd,.events=POLLIN};
    while (!*stop && poll(&peer,1,0) == 0) {
        int got = capture_read(&cap,raw+filled,sizeof(raw)-filled);
        if (got <= 0) break;
        filled += got;
        if (filled < (int)sizeof(raw)) continue;
        filled = 0;
        if (!pending && !memcmp(raw,"RIFF",4)) break;
        Frame frame;
        Audio audio;
        beam_process(beam,raw,HOP,NULL,&frame,&audio);
        if (*stop) break;
        /* The overlap-add outputs belong to the previous raw hop. */
        if (pending && publish(&out,&frame,&audio)) {
            capture_stop(&cap);
            return; /* A truncated block must be the last thing on the wire. */
        }
        memcpy(out.raw,raw,sizeof(raw));
        pending = 1;
    }
    capture_stop(&cap);
    (void)changes(&out,NULL);
}

int stream_one(int listener, Beam *beam, const char *binary, volatile sig_atomic_t *stop)
{
    struct pollfd p = {.fd=listener,.events=POLLIN};
    while (!*stop) {
        int rc = poll(&p,1,250);
        if (!rc || (rc < 0 && errno == EINTR)) continue;
        if (rc < 0 || !(p.revents & POLLIN)) return 1;
        int fd = accept(listener,NULL,NULL);
        if (fd < 0) return errno == EINTR ? 0 : 1;
        if (!fcntl(fd,F_SETFD,FD_CLOEXEC) && !fcntl(fd,F_SETFL,O_NONBLOCK))
            stream(fd,beam,binary,stop);
        close(fd);
        break;
    }
    return 0;
}
