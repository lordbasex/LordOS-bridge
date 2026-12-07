# LordOS Bridge — make (the lordbridge command and the store backend), make test (with AddressSanitizer and UBSan),
# make fuzz (clang's libFuzzer over the F-Droid reader), make clean.
CC ?= cc
CFLAGS ?= -O2 -g
WARN := -Wall -Wextra -Wpedantic -Wshadow -Wformat=2
SRC := src/main.c src/detect.c src/doctor.c src/runtimes.c
LIB := src/detect.c src/runtimes.c
# store/: the F-Droid reader (runs only inside the sandboxed helper) and the store backend
FDLIB := store/fdroid/fdindex.c store/fdroid/json.c store/fdroid/jar.c store/fdroid/inflate.c store/fdroid/crypto.c
FDHDR := $(wildcard store/fdroid/*.h)
STORESRC := store/src/store.c store/src/droid.c store/fdroid/fdindex.c store/fdroid/json.c store/fdroid/crypto.c
SAN := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer

all: build/lordbridge build/lordos-bridge-fdroid build/lordos-bridge-store
build/lordbridge: $(SRC) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(SRC)
build/lordos-bridge-fdroid: store/fdroid/fdhelper.c $(FDLIB) $(FDHDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ store/fdroid/fdhelper.c $(FDLIB)
build/lordos-bridge-store: $(STORESRC) $(FDHDR) $(wildcard store/src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(STORESRC)

test: build/detect-test build/fdroid-test build/lordos-bridge-fdroid build/lordos-bridge-store build/lordos-bridge-store-fakewd
	./build/detect-test
	./build/fdroid-test
	sh store/tests/store_cli_test.sh
	node store/tests/androidstoremodel_test.mjs
build/detect-test: tests/detect_test.c $(LIB) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(SAN) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ tests/detect_test.c $(LIB)
build/fdroid-test: store/tests/fdroid_test.c $(FDLIB) $(FDHDR)
	@mkdir -p build
	$(CC) $(SAN) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ store/tests/fdroid_test.c $(FDLIB)

# the store with waydroid looked up in store/tests/fakebin (store_cli_test.sh only; never installed)
build/lordos-bridge-store-fakewd: $(STORESRC) $(FDHDR) $(wildcard store/src/*.h)
	@mkdir -p build
	$(CC) $(SAN) $(WARN) -std=c11 -D_GNU_SOURCE -DLB_DROID_BIN_DIR='"$(CURDIR)/store/tests/fakebin"' -o $@ $(STORESRC)

# make fuzz: gcc + a small mutation driver (always available); make fuzz-libfuzzer: clang's libFuzzer
# (needs libclang-rt-19-dev). Seeds: store/tests/make-seeds.sh
fuzz: build/fdroid-fuzz-gcc
build/fdroid-fuzz-gcc: store/tests/fdroid_fuzz.c store/tests/fuzz_driver.c $(FDLIB) $(FDHDR)
	@mkdir -p build
	$(CC) $(SAN) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ store/tests/fdroid_fuzz.c store/tests/fuzz_driver.c $(FDLIB)
fuzz-libfuzzer: build/fdroid-fuzz
build/fdroid-fuzz: store/tests/fdroid_fuzz.c $(FDLIB) $(FDHDR)
	@mkdir -p build
	clang -O1 -g -fsanitize=fuzzer,address,undefined -std=c11 -D_GNU_SOURCE -o $@ store/tests/fdroid_fuzz.c $(FDLIB)

clean:
	rm -rf build
.PHONY: all test fuzz fuzz-libfuzzer clean
