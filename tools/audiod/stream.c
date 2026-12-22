#define _POSIX_C_SOURCE 200809L
#include "stream.h"
#include "capture.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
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
    fprintf(stderr,"Listening on %s. Capture starts on a stream_mono request.\n",path);
    return fd;
}

/* This deliberately supports only the compact request emitted by waked. */
static int handshake(int fd)
{
    static const char request[] = "{\"v\":1,\"id\":1,\"cmd\":\"stream_mono\",\"args\":{}}\n";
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

static void stream(int fd, Beam *beam, const char *binary, volatile sig_atomic_t *stop)
{
    static const char header[] = "{\"v\":1,\"id\":1,\"ok\":true,\"data\":{"
        "\"format\":\"pcm_s16_le\",\"rate\":16000,\"channels\":1,"
        "\"bits\":16,\"calibration_applied\":true}}\n";
    Capture cap;
    if (!handshake(fd) || *stop || capture_start(&cap,binary)) return;
    uint8_t raw[HOP*STRIDE];
    int16_t previous[HOP];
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
        /* One hop lookahead. Keep the pre-wake mix on the same sample clock
         * as the focused output. A slow consumer must never stall capture. */
        if (pending) {
            const int16_t *pcm = frame.target < 0 ? previous : audio.focus;
            if (write(fd,pcm,sizeof(previous)) != (ssize_t)sizeof(previous)) break;
        } else if (write(fd,header,sizeof(header)-1) != (ssize_t)sizeof(header)-1) break;
        memcpy(previous,audio.sum,sizeof(previous));
        pending = 1;
    }
    capture_stop(&cap);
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
