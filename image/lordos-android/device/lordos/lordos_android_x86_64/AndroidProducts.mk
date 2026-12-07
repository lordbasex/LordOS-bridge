# lordos-android: LordOS's own Android image for the lord-droid unprivileged container.
# Built on top of the Waydroid device tree (fetched by the manifest, not copied here).
PRODUCT_MAKEFILES := lordos_android_x86_64:$(LOCAL_DIR)/lordos_android_x86_64.mk

COMMON_LUNCH_CHOICES := \
    lordos_android_x86_64-user \
    lordos_android_x86_64-userdebug
