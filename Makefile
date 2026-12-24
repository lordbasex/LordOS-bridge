# LordOS Bridge — make (the lordos-bridge command and the store backend), make test (with AddressSanitizer and UBSan),
# make fuzz (a mutation driver over the F-Droid reader; fuzz-libfuzzer with clang), make clean.
# Needs libcurl (Debian: libcurl4-openssl-dev) for the Android image downloads; python3 for the CLI test's fixture
# server; node for the store model test; python3 with PIL (python3-pil), bwrap (bubblewrap) and openssl for the commercial
# list tool's tests (each prints "skipped: needs X" when its tool is missing).
CC ?= cc
CFLAGS ?= -O2 -g
WARN := -Wall -Wextra -Wpedantic -Wshadow -Wformat=2
CORE := src/detect.c src/runtimes.c src/sha256.c src/catalog.c src/fetch.c src/fetch_curl.c src/backend.c src/android.c
SRC := src/main.c src/doctor.c $(CORE)
LIB := src/detect.c src/runtimes.c
CURL_LIBS := $(shell pkg-config --libs libcurl 2>/dev/null || echo -lcurl)
SAN := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
TESTCC = $(CC) $(SAN) $(WARN) -std=c11 -D_GNU_SOURCE
# store/: the F-Droid reader (runs only inside the sandboxed helper) and the store backend
FDLIB := store/fdroid/fdindex.c store/fdroid/json.c store/fdroid/jar.c store/fdroid/apk.c store/fdroid/inflate.c store/fdroid/crypto.c
FDHDR := $(wildcard store/fdroid/*.h)
STORESRC := store/src/store.c store/src/droid.c store/fdroid/fdindex.c store/fdroid/json.c store/fdroid/crypto.c

DROID := android/launcher/ctl.c android/launcher/ctlproto.c android/launcher/main.c android/launcher/container.c android/launcher/plan.c android/launcher/seccomp.c android/launcher/wlctx.c \
	android/launcher/devices.c android/launcher/pulsefilter.c android/launcher/pulseproxy.c \
	android/launcher/share.c android/launcher/received.c android/launcher/appinst.c store/fdroid/crypto.c

all: build/lordos-bridge build/lordos-bridge-fdroid build/lordos-bridge-store build/lord-droid build/lord-droid-wm build/droidhal
build/lordos-bridge: $(SRC) $(wildcard src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(SRC) $(CURL_LIBS)
# the same command built for tests: reads $LORDOS_BRIDGE_CATALOG, accepts http://127.0.0.1, $LORDOS_BRIDGE_ARCH
build/lordos-bridge-test: $(SRC) $(wildcard src/*.h)
	@mkdir -p build
	$(TESTCC) -DLB_TESTING -o $@ $(SRC) $(CURL_LIBS)
build/lordos-bridge-fdroid: store/fdroid/fdhelper.c $(FDLIB) $(FDHDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ store/fdroid/fdhelper.c $(FDLIB)
build/lordos-bridge-store: $(STORESRC) $(FDHDR) $(wildcard store/src/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(STORESRC)

test: all build/detect-test build/android-test build/lordos-bridge-test build/lordos-bridge build/fdroid-test \
      build/lordos-bridge-fdroid build/lordos-bridge-store build/lordos-bridge-store-fakewd build/droid-test build/ctl-test build/droidwm-test build/pulse-test build/pulse-relay-test build/droidhal-test build/share-test
	./build/detect-test
	./build/droid-test
	sh tests/droid_app_cli_test.sh
	sh tests/droid_caps_test.sh
	./build/ctl-test
	./build/share-test
	./build/droidhal-test
	./build/droidwm-test
	sh tests/share_cli_test.sh
	sh tests/wm_sync_test.sh
	./build/pulse-test
	./build/pulse-relay-test
	python3 -I image/lordos-android/tests/check-no-test-apps.py --self-test
	python3 -I image/lordos-android/tests/check-user-build.py --self-test
	python3 -I image/lordos-android/tests/test_release_gate.py
	./build/android-test
	sh tests/android_cli_test.sh
	sh tests/clean_key_test.sh 2>/dev/null
	./build/fdroid-test
	sh store/tests/store_cli_test.sh
	node store/tests/androidstoremodel_test.mjs
	sh image/lordos-android/tests/clipio-test.sh
	sh image/lordos-android/tests/clipnotify-test.sh
	@# the commercial list tool (tools/commercial): its offline self-test and the two-sandbox build with sign.sh's guard
	@if ! command -v python3 >/dev/null; then echo "commercial selftest: skipped: needs python3"; \
	elif ! python3 -I -c 'import PIL' 2>/dev/null; then echo "commercial selftest: skipped: needs python3-pil"; \
	else python3 -I -B tools/commercial/selftest.py && echo "commercial selftest: ok"; fi
	@if ! command -v bwrap >/dev/null; then echo "commercial sandbox test: skipped: needs bwrap"; \
	elif ! command -v python3 >/dev/null || ! python3 -I -c 'import PIL' 2>/dev/null; then echo "commercial sandbox test: skipped: needs python3-pil"; \
	else sh tools/commercial/sandbox-test.sh; fi
build/lord-droid: $(DROID) android/launcher/droid.h android/launcher/pulse.h android/launcher/share.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ $(DROID)
build/droidhal: android/hal/droidhal.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -pthread -o $@ android/hal/droidhal.c -lm
build/droidhal-test: tests/droidhal_test.c android/hal/droidhal.c
	@mkdir -p build
	$(TESTCC) -pthread -o $@ tests/droidhal_test.c -lm
build/ctl-test: tests/ctl_test.c android/launcher/ctl.c android/launcher/ctlproto.c android/launcher/ctlproto.h android/launcher/share.c android/launcher/plan.c android/launcher/seccomp.c android/launcher/droid.h
	@mkdir -p build
	$(TESTCC) -o $@ tests/ctl_test.c android/launcher/ctl.c android/launcher/ctlproto.c android/launcher/share.c android/launcher/plan.c android/launcher/seccomp.c
build/droid-test: tests/droid_test.c android/launcher/plan.c android/launcher/seccomp.c android/launcher/appinst.c store/fdroid/crypto.c android/launcher/droid.h
	@mkdir -p build
	$(TESTCC) -o $@ tests/droid_test.c android/launcher/plan.c android/launcher/seccomp.c android/launcher/appinst.c store/fdroid/crypto.c
SHARE := android/launcher/share.c android/launcher/received.c android/launcher/plan.c
build/share-test: tests/share_test.c $(SHARE) android/launcher/share.h android/launcher/droid.h
	@mkdir -p build
	$(TESTCC) -o $@ tests/share_test.c $(SHARE)
build/pulse-test: tests/pulse_test.c android/launcher/pulsefilter.c android/launcher/pulse.h
	@mkdir -p build
	$(TESTCC) -o $@ tests/pulse_test.c android/launcher/pulsefilter.c
build/pulse-relay-test: tests/pulse_relay_test.c android/launcher/pulsefilter.c android/launcher/pulseproxy.c android/launcher/pulse.h
	@mkdir -p build
	$(TESTCC) -o $@ tests/pulse_relay_test.c android/launcher/pulsefilter.c android/launcher/pulseproxy.c
build/detect-test: tests/detect_test.c $(LIB) $(wildcard src/*.h)
	@mkdir -p build
	$(TESTCC) -o $@ tests/detect_test.c $(LIB)
build/android-test: tests/android_test.c $(CORE) $(wildcard src/*.h)
	@mkdir -p build
	$(TESTCC) -DLB_TESTING -o $@ tests/android_test.c $(CORE) $(CURL_LIBS)
build/fdroid-test: store/tests/fdroid_test.c $(FDLIB) $(FDHDR)
	@mkdir -p build
	$(TESTCC) -o $@ store/tests/fdroid_test.c $(FDLIB)

# the store with waydroid looked up in store/tests/fakebin (store_cli_test.sh only; never installed)
build/lordos-bridge-store-fakewd: $(STORESRC) $(FDHDR) $(wildcard store/src/*.h)
	@mkdir -p build
	$(TESTCC) -DLB_DROID_BIN_DIR='"$(CURDIR)/store/tests/fakebin"' -o $@ $(STORESRC)

# make fuzz: gcc + a small mutation driver (always available); make fuzz-libfuzzer: clang's libFuzzer
# (needs libclang-rt-19-dev). Seeds: store/tests/make-seeds.sh
fuzz: build/fdroid-fuzz-gcc build/droidhal-fuzz-gcc build/share-fuzz-gcc
# the share name cleaner, argument checks and LordOSShare's answers: build/share-fuzz-gcc 60 tests/share-seeds/*
build/share-fuzz-gcc: tests/share_fuzz.c store/tests/fuzz_driver.c android/launcher/share.c android/launcher/share.h
	@mkdir -p build
	$(TESTCC) -o $@ tests/share_fuzz.c store/tests/fuzz_driver.c android/launcher/share.c
# droidhal's parcels: build/droidhal-fuzz-gcc 60 tests/droidhal-seeds/*
build/droidhal-fuzz-gcc: tests/droidhal_fuzz.c store/tests/fuzz_driver.c android/hal/droidhal.c
	@mkdir -p build
	$(TESTCC) -pthread -o $@ tests/droidhal_fuzz.c store/tests/fuzz_driver.c -lm
build/fdroid-fuzz-gcc: store/tests/fdroid_fuzz.c store/tests/fuzz_driver.c $(FDLIB) $(FDHDR)
	@mkdir -p build
	$(TESTCC) -o $@ store/tests/fdroid_fuzz.c store/tests/fuzz_driver.c $(FDLIB)
fuzz-libfuzzer: build/fdroid-fuzz
build/fdroid-fuzz: store/tests/fdroid_fuzz.c $(FDLIB) $(FDHDR)
	@mkdir -p build
	clang -O1 -g -fsanitize=fuzzer,address,undefined -std=c11 -D_GNU_SOURCE -o $@ store/tests/fdroid_fuzz.c $(FDLIB)

DWM := android/wm/droidwm.c
build/lord-droid-wm: android/wm/main.c $(DWM) android/wm/droidwm.h android/launcher/share.c android/launcher/share.h android/launcher/ctlproto.c android/launcher/ctlproto.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) -std=c11 -D_GNU_SOURCE -o $@ android/wm/main.c $(DWM) android/launcher/share.c android/launcher/ctlproto.c
build/droidwm-test: tests/droidwm_test.c $(DWM) android/wm/droidwm.h
	@mkdir -p build
	$(TESTCC) -o $@ tests/droidwm_test.c $(DWM)
clean:
	rm -rf build
.PHONY: all test fuzz fuzz-libfuzzer clean
