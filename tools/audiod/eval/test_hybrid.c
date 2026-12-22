/* Deterministic overload test. The trained network runs in check_listener.
 * Here an isolated stream needs four contiguous blocks to score highly. */
#include "../wake/detect.h"
#include <assert.h>
#include <string.h>

void model_reset(Model *m, History *h)
{
    (void)m;
    *h = (History){0};
}

float model_score(Model *m, History *h, const int16_t pcm[BLOCK])
{
    (void)m;
    return ++h->frames >= 4 && pcm[0] != 0 ? .95f : 0;
}

int main(void)
{
    Detector *d = detector_new(NULL,HYBRID,NULL,NULL);
    assert(d);
    Listener p = {.count=2,.id={12,13},.angle={20,170}};
    for (int i = 0; i < LISTENER_HOP; ++i) {
        p.pcm[0][i] = 1200;
        p.pcm[1][i] = 200;
    }
    char event[256];
    int wakes = 0;
    for (; p.sample <= 16*BLOCK; p.sample += LISTENER_HOP) {
        /* The third side block is still outstanding. The guard must
         * finish that job, then skip exactly five more blocks. */
        detector_backlog(d,p.sample == 3*BLOCK ? 8 : 0);
        detector_feed(d,&p,event);
        if (p.sample == 8*BLOCK) {
            Work w = detector_work(d);
            assert(w.discovery == 8 && w.extra == 3 && w.guarded == 5);
        }
        if (*event) {
            ++wakes;
            /* The new stream starts at block 9. Support at 12 and 13,
             * followed by two arbitration blocks, permits a wake at 15. */
            assert(p.sample == 15*BLOCK);
            assert(strstr(event,"\"source_id\":12,"));
        }
    }
    Work w = detector_work(d);
    assert(w.discovery == 16 && w.extra == 11 && w.starts == 2 && wakes == 1);
    detector_free(d);
    return 0;
}
