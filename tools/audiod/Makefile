CC ?= cc
CFLAGS ?= -O3 -g0
WARN = -std=c11 -Wall -Wextra -Werror
DIR ?= build
SRC = main.c beam.c capture.c stream.c report.c
BIN = $(DIR)/audiod

all: $(BIN)

$(BIN): $(SRC) beam.h session.h capture.h stream.h $(DIR)/viewer.h
	$(CC) $(CFLAGS) $(WARN) -I$(DIR) $(SRC) $(LDFLAGS) -lm -o $@

$(DIR)/viewer.h: viewer.html
	mkdir -p $(DIR)
	python3 -c 'import pathlib,sys; b=pathlib.Path(sys.argv[1]).read_bytes(); print("static const unsigned char viewer[] = {", ",".join(map(str,b)), "};")' $< > $@

test:
	cd ../.. && python3 -B -m unittest tools.test_audiod -v

.PHONY: all test
