#ifndef AUDIOD_STREAM_H
#define AUDIOD_STREAM_H

#include "beam.h"
#include <signal.h>

int stream_listen(const char *path);
int stream_one(int listener, Beam *beam, const char *binary, volatile sig_atomic_t *stop);

#endif
