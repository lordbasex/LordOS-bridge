# lordos-android product (x86_64). Everything Waydroid's product brings, then:
# - our names (technical id "lordos-android"; user-facing text says "LordOS"),
# - the slimming overrides (LordOSSlim, Android.mk; every removal is listed in docs/ANDROID-IMAGE.md §4),
# - our minimal HOME (LordOSHome) instead of Trebuchet,
# - LordOSIconExport: app icons and labels for LordOS (/data/lordos/icons, docs/ANDROID.md §3.2),
# - LordOSShare + LordOSShareTarget: files between LordOS and Android apps (docs/proto/android-share-dnd.md),
# - LordOS boot animation, wallpaper and accent.
# No Google proprietary prebuilts: no ARM translation (libndk_translation) and no Widevine, like Waydroid's
# VANILLA images (Waydroid's 23.2 product turns both on by default). No GApps either.
ANDROID_USE_GAPPS := false
ANDROID_USE_NDK_TRANSLATION := false
ANDROID_USE_WIDEVINE := false
# 64-bit only (docs/ANDROID-IMAGE.md §4.2): Waydroid's x86_64_only product is its x86_64 product with
# core_64_bit_only.mk (no 32-bit zygote, no 32-bit apps); the board (BoardConfig.mk) drops the second arch.
$(call inherit-product, device/waydroid/waydroid/waydroid_x86_64_only/lineage_waydroid_x86_64_only.mk)

PRODUCT_NAME := lordos_android_x86_64
PRODUCT_DEVICE := lordos_android_x86_64
PRODUCT_BRAND := LordOS
PRODUCT_MANUFACTURER := LordOS
PRODUCT_MODEL := LordOS
PRODUCT_SYSTEM_NAME := lordos_android
PRODUCT_SYSTEM_DEVICE := lordos_android

PRODUCT_PACKAGES += LordOSSlim LordOSHome LordOSIconExport LordOSShare LordOSShareTarget lordos-no-printing.xml lordos-no-bluetooth.xml

# waydroid.blacklist_apps: our HOME never becomes a LordOS window (the hwcomposer reads it once, when it opens).
# No telephony, Bluetooth or NFC feature flags: apps that require them are filtered by the Store,
# and apps that only use them optionally see "not present".
PRODUCT_PROPERTY_OVERRIDES += \
    ro.lordos.android=1 \
    ro.lordos.apex.flattened=true \
    ro.radio.noril=1 \
    ro.telephony.default_network= \
    config.disable_bluetooth=true \
    ro.config.low_ram=false \
    persist.waydroid.multi_windows=true \
    persist.waydroid.reconnect_on_close=false \
    debug.stagefright.c2-poolmask=0xd0000 \
    waydroid.blacklist_apps=org.lordos.home

# persist.waydroid.reconnect_on_close=false: the hwcomposer dropped and remade its whole Wayland connection whenever
# the last window was closed from the host (a workaround for a shell that stops presenting a client's windows,
# qtmir); lord-server keeps the session presentable, and the reconnect re-created the closed task's window (LordOS QA
# 2026-12-13, r15e). debug.stagefright.c2-poolmask=0xd0000 (ION | BUFFERQUEUE | BLOB): Codec2's linear buffers come
# from gralloc BLOB buffers instead of the "system" DMA-BUF heap, which the container does not have and is not given:
# MediaRecorder, SoundPool and every MediaCodec with ByteBuffers failed with NO_MEMORY (R-1).

# TEST (userdebug) images only: an 8 MiB log buffer (etc/lordos-test-logd.rc). PRODUCT_PACKAGES_DEBUG is
# installed in userdebug and eng builds, never in a user (release) build.
# Lighter and faster (docs/ANDROID-IMAGE.md §4, round 14), in the product partition so they override the vendor's:
# - service.sf.prime_shader_cache=0: SurfaceFlinger otherwise compiles 140 shaders at every boot (10 s with
#   software rendering), and system_server waits for the display meanwhile (WaitForDisplay 7.2 s -> 16 ms);
# (64-bit only is now the whole build: see the inherit above and BoardConfig.mk.)
PRODUCT_PRODUCT_PROPERTIES += \
    service.sf.prime_shader_cache=0

# The image's own build number and day (LordOS's Settings > Android shows "Android 17 · LordOS (build 26)"; lord-droid
# reads them from product/etc/build.prop: droid.h, droid_image_info). build-host.sh (TEST) and build.sh build (release)
# export them, checked there: LORDOS_IMAGE_BUILD digits with at most one lowercase letter after them (26, 25b), at most
# 8 characters, the same number as the dist directory's -b<N>; LORDOS_IMAGE_DATE YYYYMMDD. A build started without
# them (a quick `make` of one module) has neither property, and LordOS then shows "Android 17 · LordOS".
ifneq ($(LORDOS_IMAGE_BUILD),)
PRODUCT_PRODUCT_PROPERTIES += ro.lordos.image.build=$(LORDOS_IMAGE_BUILD)
endif
ifneq ($(LORDOS_IMAGE_DATE),)
PRODUCT_PRODUCT_PROPERTIES += ro.lordos.image.date=$(LORDOS_IMAGE_DATE)
endif
PRODUCT_PACKAGES_DEBUG += lordos-test-logd.rc

# LOCAL_PATH is not set while product makefiles are read; the path is spelled out.
DEVICE_PACKAGE_OVERLAYS += device/lordos/lordos_android_x86_64/overlay

# Freeform windowing by default on the Android display (each app its own size and its own LordOS window).
PRODUCT_COPY_FILES += \
    device/lordos/lordos_android_x86_64/display_settings.xml:$(TARGET_COPY_OUT_PRODUCT)/etc/display_settings.xml

# Boot animation made by bootanimation/make-bootanimation.sh from LordOS's crown (original LordOS art); build.sh
# copy-device puts it next to this file in the source tree (never committed).
ifneq ($(wildcard device/lordos/lordos_android_x86_64/media/bootanimation.zip),)
PRODUCT_COPY_FILES += \
    device/lordos/lordos_android_x86_64/media/bootanimation.zip:$(TARGET_COPY_OUT_PRODUCT)/media/bootanimation.zip
endif
