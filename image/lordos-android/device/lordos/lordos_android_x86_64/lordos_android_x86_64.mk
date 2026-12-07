# lordos-android product (x86_64). Everything Waydroid's product brings, then:
# - our names (technical id "lordos-android"; user-facing text says "LordOS"),
# - the slimming overrides (LordOSSlim, Android.mk; every removal is listed in docs/ANDROID-IMAGE.md §4),
# - our minimal HOME (LordOSHome) instead of Trebuchet,
# - LordOSIconExport: app icons and labels for LordOS (/data/lordos/icons, docs/ANDROID.md §3.2),
# - LordOS boot animation, wallpaper and accent.
# No Google proprietary prebuilts: no ARM translation (libndk_translation) and no Widevine, like Waydroid's
# VANILLA images (Waydroid's 23.2 product turns both on by default). No GApps either.
ANDROID_USE_GAPPS := false
ANDROID_USE_NDK_TRANSLATION := false
ANDROID_USE_WIDEVINE := false
$(call inherit-product, device/waydroid/waydroid/waydroid_x86_64/lineage_waydroid_x86_64.mk)

PRODUCT_NAME := lordos_android_x86_64
PRODUCT_DEVICE := lordos_android_x86_64
PRODUCT_BRAND := LordOS
PRODUCT_MANUFACTURER := LordOS
PRODUCT_MODEL := LordOS
PRODUCT_SYSTEM_NAME := lordos_android
PRODUCT_SYSTEM_DEVICE := lordos_android

PRODUCT_PACKAGES += LordOSSlim LordOSHome LordOSIconExport lordos-no-printing.xml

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
    waydroid.blacklist_apps=org.lordos.home

# TEST (userdebug) images only: an 8 MiB log buffer, so a boot's hwcomposer and task lines are still
# there when a test reads them (256 KiB is gone within a minute). A release (user) build keeps the default.
ifneq ($(TARGET_BUILD_VARIANT),user)
PRODUCT_PROPERTY_OVERRIDES += ro.logd.size=8M
endif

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
