# LordBridge — make (the lordbridge command), make test (with AddressSanitizer and UBSan), make clean.
CC ?= cc
CFLAGS ?= -O2 -g
WARN := -Wall -Wextra -Wpedantic -Wshadow -Wformat=2
SRC := src/main.c src/detect.c src/doctor.c src/runtimes.c
LIB := src/detect.c src/runtimes.c

all: build/lordbridge build/lord-droid-wm
build/lordbridge: $(SRC) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(SRC)
test: build/detect-test build/droidwm-test
	./build/detect-test
	./build/droidwm-test
build/detect-test: tests/detect_test.c $(LIB) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) -O1 -g $(WARN) -std=c11 -D_GNU_SOURCE -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ tests/detect_test.c $(LIB)
DWM := android/wm/droidwm.c
build/lord-droid-wm: android/wm/main.c $(DWM) android/wm/droidwm.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ android/wm/main.c $(DWM)
build/droidwm-test: tests/droidwm_test.c $(DWM) android/wm/droidwm.h
	@mkdir -p build
	$(CC) -O1 -g $(WARN) -std=c11 -D_GNU_SOURCE -fsanitize=address,undefined -fno-omit-frame-pointer -o $@ tests/droidwm_test.c $(DWM)
clean:
	rm -rf build
.PHONY: all test clean
