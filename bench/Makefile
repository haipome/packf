CC     ?= cc
CFLAGS ?= -O2
CFLAGS += -std=c99 -Wall -Wextra -I..

bench: bench.c ../packf.c ../packf.h
	$(CC) $(CFLAGS) -o $@ bench.c ../packf.c

# JSON baselines: make json CJSON=/path/to/cJSON YYJSON=/path/to/yyjson/src
json: bench.c ../packf.c ../packf.h
	$(CC) $(CFLAGS) -DWITH_JSON -I$(CJSON) -I$(YYJSON) -o bench bench.c ../packf.c \
		$(CJSON)/cJSON.c $(YYJSON)/yyjson.c

clean:
	rm -f bench

.PHONY: json clean
