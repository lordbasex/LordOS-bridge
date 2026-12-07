# LordBridge — make (the lordos-bridge command), make test (with AddressSanitizer and UBSan), make clean.
# Needs libcurl (Debian: libcurl4-openssl-dev) for the Android image downloads; python3 for the CLI test's fixture server.
CC ?= cc
CFLAGS ?= -O2 -g
WARN := -Wall -Wextra -Wpedantic -Wshadow -Wformat=2
CORE := src/detect.c src/runtimes.c src/sha256.c src/catalog.c src/fetch.c src/fetch_curl.c src/backend.c src/android.c
SRC := src/main.c src/doctor.c $(CORE)
LIB := src/detect.c src/runtimes.c
CURL_LIBS := $(shell pkg-config --libs libcurl 2>/dev/null || echo -lcurl)
TESTCC = $(CC) -O1 -g $(WARN) -std=c11 -D_GNU_SOURCE -fsanitize=address,undefined -fno-omit-frame-pointer

all: build/lordos-bridge
build/lordos-bridge: $(SRC) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(SRC) $(CURL_LIBS)
# the same command built for tests: reads $LORDOS_BRIDGE_CATALOG, accepts http://127.0.0.1, $LORDOS_BRIDGE_ARCH
build/lordos-bridge-test: $(SRC) $(wildcard src/*.h)
	@mkdir -p build
	$(TESTCC) -DLB_TESTING -o $@ $(SRC) $(CURL_LIBS)
test: build/detect-test build/android-test build/lordos-bridge-test build/lordos-bridge
	./build/detect-test
	./build/android-test
	sh tests/android_cli_test.sh
	sh tests/clean_key_test.sh 2>/dev/null
build/detect-test: tests/detect_test.c $(LIB) $(wildcard src/*.h)
	@mkdir -p build
	$(TESTCC) -o $@ tests/detect_test.c $(LIB)
build/android-test: tests/android_test.c $(CORE) $(wildcard src/*.h)
	@mkdir -p build
	$(TESTCC) -DLB_TESTING -o $@ tests/android_test.c $(CORE) $(CURL_LIBS)
clean:
	rm -rf build
.PHONY: all test clean
