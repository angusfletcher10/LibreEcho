CC ?= cc
CFLAGS ?= -O3 -g0
WARN = -std=c11 -Wall -Wextra -Werror
DIR ?= build
EARS = beam.c ears.c spatial.c
HEADERS = beam.h fft.h ears.h spatial.h listener.h
SRC = main.c $(EARS) capture.c stream.c report.c
BIN = $(DIR)/audiod

all: $(BIN) ringd

ringd: $(DIR)/ringd

$(DIR)/ringd: ring/main.c ring.h listener.h
	mkdir -p $(DIR)
	$(CC) $(CFLAGS) $(WARN) ring/main.c $(LDFLAGS) -o $@

$(BIN): $(SRC) $(HEADERS) session.h capture.h stream.h $(DIR)/viewer.h
	$(CC) $(CFLAGS) $(WARN) -I$(DIR) $(SRC) $(LDFLAGS) -lm -o $@

$(DIR)/viewer.h: viewer.html
	mkdir -p $(DIR)
	python3 -c 'import pathlib,sys; b=pathlib.Path(sys.argv[1]).read_bytes(); print("static const unsigned char viewer[] = {", ",".join(map(str,b)), "};")' $< > $@

ORT_INCLUDE ?= build/ort/include
WAKE = wake/model.c wake/detect.c wake/hybrid.c
WAKE_HEADERS = wake/model.h wake/detect.h wake/hybrid.h listener.h $(ORT_INCLUDE)/onnxruntime_c_api.h
waked: $(DIR)/waked
wake-replay: $(DIR)/wake-replay

$(DIR)/waked: wake/main.c ring.h wake/stock.c wake/stock.h capture.c capture.h $(WAKE) $(WAKE_HEADERS)
	mkdir -p $(DIR)
	$(CC) $(CFLAGS) $(WARN) -I$(ORT_INCLUDE) wake/main.c wake/stock.c capture.c $(WAKE) $(LDFLAGS) -pthread -ldl -lm -o $@

$(DIR)/wake-replay: eval/replay.c $(WAKE) $(EARS) $(WAKE_HEADERS) $(HEADERS)
	mkdir -p $(DIR)
	$(CC) $(CFLAGS) $(WARN) -I$(ORT_INCLUDE) eval/replay.c $(WAKE) $(EARS) $(LDFLAGS) -pthread -ldl -lm -o $@

test:
	cd ../.. && python3 -B -m unittest tools.test_audiod -v

ORT_LIB ?= build/ort/lib/libonnxruntime.dylib
evaluate: wake-replay
	python3 -B -m eval.paired --runtime "$(abspath $(ORT_LIB))"

scorecard:
	python3 -B -m eval.paired --report eval/paired-results.csv

test-waked: waked wake-replay
	cd ../.. && ORT_LIB="$(abspath $(ORT_LIB))" python3 -B -m unittest tools.test_audiod.Audiod.check_alexa_live tools.test_audiod.Audiod.check_hybrid_live tools.test_audiod.Audiod.check_stock_live tools.audiod.eval.check_listener -v

.PHONY: all test test-waked waked wake-replay evaluate scorecard ringd
