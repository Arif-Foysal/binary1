CC = gcc
UNAME := $(shell uname -s)
ifeq ($(UNAME), Darwin)
  CFLAGS = -O2 -mcpu=native -Wall -Wextra -std=c11
else
  CFLAGS = -O2 -march=native -Wall -Wextra -std=c11 -D_GNU_SOURCE
endif
LDFLAGS = -lm

SRCS = baseline.c wavefront.c eytzinger.c bench.c
OBJS = $(SRCS:.c=.o)
TARGET = bench

all: $(TARGET) bench_review bench_alignment

$(TARGET): $(OBJS) search.h
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

%.o: %.c search.h
	$(CC) $(CFLAGS) -c $< -o $@

bench_review: bench_review.c baseline.c wavefront.c eytzinger.c search.h
	$(CC) $(CFLAGS) -o $@ bench_review.c baseline.c wavefront.c eytzinger.c $(LDFLAGS)

bench_alignment: bench_alignment.c baseline.c wavefront.c eytzinger.c search.h
	$(CC) $(CFLAGS) -o $@ bench_alignment.c baseline.c wavefront.c eytzinger.c $(LDFLAGS)

clean:
	rm -f $(OBJS) $(TARGET) bench_review bench_alignment

.PHONY: all clean
