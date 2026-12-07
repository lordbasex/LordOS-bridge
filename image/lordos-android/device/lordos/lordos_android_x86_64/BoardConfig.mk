# The board is Waydroid's x86_64 container board; lordos-android only changes the product.
include device/waydroid/waydroid/waydroid_x86_64/BoardConfig.mk

# Our release keys (generated on the build VM by keys/make-keys.sh, never committed).
ifneq ($(wildcard $(LORDOS_ANDROID_KEYS)/releasekey.x509.pem),)
PRODUCT_DEFAULT_DEV_CERTIFICATE := $(LORDOS_ANDROID_KEYS)/releasekey
endif
