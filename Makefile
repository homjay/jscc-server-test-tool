# Deep JSCC Server C test client build rules

CC = gcc
CFLAGS = -Wall -O2
LDFLAGS = -lcurl

all: test_api

test_api: test_api.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f test_api
	rm -rf tmp/
