# LordBridge — make (the lordbridge command), make test (with AddressSanitizer and UBSan), make clean.
CC ?= cc
CFLAGS ?= -O2 -g
WARN := -Wall -Wextra -Wpedantic -Wshadow -Wformat=2
SRC := src/main.c src/detect.c src/doctor.c src/runtimes.c
LIB := src/detect.c src/runtimes.c

DROID := android/launcher/main.c android/launcher/container.c android/launcher/plan.c android/launcher/seccomp.c android/launcher/wlctx.c

all: build/lordbridge build/lord-droid
build/lordbridge: $(SRC) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(SRC)
test: build/detect-test build/droid-test
	./build/detect-test
	./build/droid-test
build/lord-droid: $(DROID) android/launcher/droid.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(DROID)
build/droid-test: tests/droid_test.c android/launcher/plan.c android/launcher/seccomp.c android/launcher/droid.h
	@mkdir -p build
	$(CC) -O1 -g $(WARN) -std=c11 -D_GNU_SOURCE -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ tests/droid_test.c android/launcher/plan.c android/launcher/seccomp.c
build/detect-test: tests/detect_test.c $(LIB) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) -O1 -g $(WARN) -std=c11 -D_GNU_SOURCE -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ tests/detect_test.c $(LIB)
clean:
	rm -rf build
.PHONY: all test clean
