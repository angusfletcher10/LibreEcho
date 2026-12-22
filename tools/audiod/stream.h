#ifndef AUDIOD_STREAM_H
#define AUDIOD_STREAM_H

#include "beam.h"
#include <signal.h>

int stream_listen(const char *path);
/* Serve one capture session shared by all live subscriptions. The caller
 * supplies a fresh beam for the next session, including after a mute or gap. */
int stream_one(int listener, Beam *beam, const char *binary, volatile sig_atomic_t *stop);

#endif
