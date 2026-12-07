# The board is Waydroid's x86_64 container board; lordos-android only changes the product.
include device/waydroid/waydroid/waydroid_x86_64/BoardConfig.mk

# Signing fails closed. A user build must declare how it is signed; it never falls back silently to the
# AOSP/LineageOS test keys:
#   LORDOS_ANDROID_SIGNING=target-files  the normal path: build.sh makes target-files, and sign.sh (the
#                                        separate signing user) re-signs every APK/APEX with our keys and
#                                        refuses any test key left (docs/ANDROID-IMAGE.md §6).
#   LORDOS_ANDROID_SIGNING=inline        signs at build time with LORDOS_ANDROID_KEYS (only for a host whose
#                                        build user may hold the keys; not our setup).
# userdebug/eng builds are test builds and may use test keys; they are never published.
ifeq ($(TARGET_BUILD_VARIANT),user)
  ifeq ($(LORDOS_ANDROID_SIGNING),target-files)
  else ifeq ($(LORDOS_ANDROID_SIGNING),inline)
    $(foreach k,releasekey platform shared media networkstack sdk_sandbox bluetooth,\
      $(if $(and $(wildcard $(LORDOS_ANDROID_KEYS)/$(k).x509.pem),$(wildcard $(LORDOS_ANDROID_KEYS)/$(k).pk8)),,\
        $(error lordos-android: missing signing key $(LORDOS_ANDROID_KEYS)/$(k))))
    PRODUCT_DEFAULT_DEV_CERTIFICATE := $(LORDOS_ANDROID_KEYS)/releasekey
  else
    $(error lordos-android: user build without LORDOS_ANDROID_SIGNING=target-files|inline; refusing to sign with test keys)
  endif
endif
