#ifndef WAKED_DETECT_H
#define WAKED_DETECT_H
#include "../listener.h"
#include "model.h"

/* The live backend asks audiod for a mono history ending at 'end'.
 * Offline tests use the same request on a simulated capture session. */
typedef int (*HistoryRequest)(void *ctx, uint64_t end, int samples, int angle, int16_t *mono);

typedef enum { FULL, TRACKS_ONLY, REPLAY_ONLY, CENTER_ONLY, SPATIAL, COMBINED } Mode;
typedef struct Detector Detector;
typedef int (*HoldRequest)(void *ctx, int id, unsigned ms);
void detector_set_hold(Detector *d, HoldRequest hold);
int parse_mode(const char *name, Mode *mode);
Detector *detector_new(Model *model, Mode mode, HistoryRequest request, void *ctx);
void detector_free(Detector *d);
/* At most one event per hop. Output is empty or one complete JSON line. */
void detector_feed(Detector *d, const Listener *p, char event[256]);
#endif
