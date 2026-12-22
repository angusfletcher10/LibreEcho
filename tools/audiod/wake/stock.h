#ifndef WAKED_STOCK_H
#define WAKED_STOCK_H
#include "detect.h"

/* Optional LibreEcho v1 compatibility. Call serially under the live lock. */
typedef struct Stock Stock;
Stock *stock_open(const char *path);
void stock_close(Stock *s);
void stock_service(Stock *s, const Listener *p);
void stock_processed(Stock *s, const Detection *wake);
void stock_disconnect(Stock *s);
#endif
