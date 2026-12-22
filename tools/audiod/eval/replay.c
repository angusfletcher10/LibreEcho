/* Test-only adapter for recorded stream_sources and arrayd's fourth slot.
 * Both sides call the same native code as the two live processes. */
#include "../ears.h"
#include "../wake/detect.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint64_t sample;
    int count, id[SOURCES], angle[SOURCES];
    uint8_t raw[HOP*STRIDE];
    int16_t pcm[SOURCES][HOP];
} Packet;

static int history(void *ears, uint64_t end, int n, int angle, int16_t *mono)
{
    return ears_history(ears, end, n, angle, mono);
}

/* Accept the compact stream.c v1 grammar only. Never continue a model
 * history across a gap, an invalid length, or a truncated payload. */
static int read_packet(FILE *in, Packet *p, uint64_t expected)
{
    char line[512];
    int used;
    for (;;) {
        if (!fgets(line, sizeof(line), in)) return feof(in) ? 0 : -1;
        used = 0;
        sscanf(line, "{\"type\":\"audio\",\"sample\":%19" SCNu64
               ",\"samples\":256,\"raw_bytes\":6912,\"sources\":[%n", &p->sample, &used);
        if (used) break;
        char action[16];
        int id;
        sscanf(line, "{\"type\":\"%15[a-z_]\",\"sample\":%19" SCNu64 ",\"id\":%9d}%n",
               action, &p->sample, &id, &used);
        if (!used || strcmp(line+used, "\n") || p->sample != expected || id <= 0 ||
            (strcmp(action, "source_added") && strcmp(action, "source_removed"))) return -1;
    }
    if (p->sample != expected) return -1;
    p->count = 0;
    const char *s = line+used;
    while (*s != ']') {
        int i = p->count;
        if (i == SOURCES || (i && *s++ != ',')) return -1;
        used = 0;
        sscanf(s, "{\"id\":%9d,\"azimuth_deg\":%3d}%n", &p->id[i], &p->angle[i], &used);
        if (!used || p->id[i] <= 0 || p->angle[i] < 0 || p->angle[i] >= 360) return -1;
        for (int j = 0; j < i; j++) if (p->id[i] == p->id[j]) return -1;
        p->count++;
        s += used;
    }
    if (strcmp(s, "]}\n") || fread(p->raw, 1, sizeof(p->raw), in) != sizeof(p->raw) ||
        fread(p->pcm, sizeof(p->pcm[0]), p->count, in) != (size_t)p->count) return -1;
    return 1;
}

static int offline(Detector *d, Ears *ears)
{
    Packet p;
    char event[256];
    for (uint64_t sample = 0;; sample += HOP) {
        int rc = read_packet(stdin, &p, sample);
        if (rc <= 0) return rc;
        Listener listener;
        ears_push(ears, p.raw, NULL, NULL, &listener);
        listener.count = p.count;
        for (int i = 0; i < p.count; i++) {
            listener.id[i] = p.id[i];
            listener.angle[i] = p.angle[i];
            memcpy(listener.pcm[i], p.pcm[i], sizeof(p.pcm[i]));
        }
        detector_feed(d, &listener, event);
        if (*event && fputs(event, stdout) == EOF) return -1;
    }
}

int main(int argc, char **argv)
{
    if (argc != 8 || strcmp(argv[1], "--models") || strcmp(argv[3], "--runtime") ||
        strcmp(argv[5], "--mode") || strcmp(argv[7], "--stdin")) return 2;
    Mode mode;
    if (!parse_mode(argv[6], &mode)) return 2;
    Model *model = model_open(argv[4], argv[2]);
    if (!model) return 1;
    Ears *ears = ears_new(NULL);
    if (!ears) return 1;
    if (mode != SPATIAL && mode != COMBINED) ears_disable_discovery(ears);
    Detector *d = detector_new(model, mode, history, ears);
    if (!d) return 1;
    int rc = offline(d, ears);
    detector_free(d);
    ears_free(ears);
    model_close(model);
    return rc ? 1 : 0;
}
