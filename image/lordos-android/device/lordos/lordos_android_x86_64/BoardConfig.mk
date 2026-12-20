# The board is Waydroid's x86_64 container board; lordos-android only changes the product.
include device/waydroid/waydroid/waydroid_x86_64/BoardConfig.mk
# 64-bit only (docs/ANDROID-IMAGE.md §4.2), as Waydroid's x86_64_only board, whose Mesa driver list we do not take
# (it drops radeonsi and i915): no second arch, so no /system/lib, /vendor/lib or 32-bit APEX payloads.
TARGET_2ND_CPU_ABI :=
TARGET_2ND_CPU_ABI2 :=
TARGET_2ND_CPU_VARIANT :=
TARGET_2ND_ARCH :=
TARGET_2ND_ARCH_VARIANT :=
AUDIOSERVER_MULTILIB := first
# One ringtone and one alarm, the defaults (ro.config.ringtone Ring_Synth_04, ro.config.alarm_alert Hassium; docs/
# ANDROID-IMAGE.md §4.2). AOSP and LineageOS add about 170 of them from several makefiles; the product's copy list is
# final here and still writable until main.mk locks it. Notification and UI sounds all stay.
LORDOS_TONES_KEPT := %/media/audio/ringtones/Ring_Synth_04.ogg %/media/audio/alarms/Hassium.ogg
PRODUCT_COPY_FILES := $(foreach f,$(PRODUCT_COPY_FILES),$(if $(or $(filter $(LORDOS_TONES_KEPT),$(f)),\
    $(if $(findstring /media/audio/ringtones/,$(f))$(findstring /media/audio/alarms/,$(f)),,1)),$(f)))

# lord-droid loop-mounts system.img and vendor.img as ext4 only, and sign.sh accepts only ext4 (no erofs check yet).
# Waydroid's 23.2 board builds an erofs system image; ours stays ext4.
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := ext4
# Waydroid's board reports a Google device's fingerprint for GApps; lordos-android has no GApps and reports its own.
BUILD_FINGERPRINT :=
# No ARM translator in the image (lordos_android_x86_64.mk), so no arm64 native-bridge variants of the libraries.
TARGET_NATIVE_BRIDGE_ABI :=
TARGET_NATIVE_BRIDGE_ARCH :=
TARGET_NATIVE_BRIDGE_ARCH_VARIANT :=
TARGET_NATIVE_BRIDGE_CPU_VARIANT :=
# Mesa's Vulkan driver for NVIDIA (nouveau/NVK) is written in Rust and needs rustc with Android targets, bindgen and
# cbindgen on the build host; Waydroid's x86_64 board adds it. Left out of the TEST image (no Rust toolchain on the
# shared host); the GL drivers, Intel/AMD Vulkan, lavapipe (swrast) and virtio stay.
BOARD_MESA3D_VULKAN_DRIVERS := $(filter-out nouveau,$(BOARD_MESA3D_VULKAN_DRIVERS))
# Android 17 (lineage-24.0): Mesa's meson build writes into prebuilts/mesa-tools, which the build's read-only
# source tree refuses. Same allowlist as WayDroid-ATV's lineage-24.0 board ("Suppress EROFS error when building
# Mesa on A17", SupeChicken666); a no-op on lineage-23.2.
BUILD_BROKEN_SRC_DIR_RW_ALLOWLIST += $(abspath prebuilts/mesa-tools)

# Android 17 (lineage-24.0): libui refuses gralloc 2/3 at device API level 36+ ("gralloc-mapper is missing"). Without a
# GPU, lord-droid uses the software gralloc (ro.hardware.gralloc=default), which only has a HIDL 2.0 mapper, so
# SurfaceFlinger and the composer aborted on the test VM. LineageOS's libui:legacy_gralloc keeps 2/3 as a fallback;
# with a GPU, mapper 5 and 4 are still tried first (minigbm). lineage-23.2's libui has no such variable: a no-op there.
$(call soong_config_set_bool,libui,legacy_gralloc,true)
# Flattened APEX payloads (flatten-apex.py, docs/ANDROID-IMAGE.md §3.5): their executables need 0755.
TARGET_FS_CONFIG_GEN += device/lordos/lordos_android_x86_64/config.fs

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
    $(foreach k,releasekey platform shared media networkstack sdk_sandbox bluetooth nfc,\
      $(if $(and $(wildcard $(LORDOS_ANDROID_KEYS)/$(k).x509.pem),$(wildcard $(LORDOS_ANDROID_KEYS)/$(k).pk8)),,\
        $(error lordos-android: missing signing key $(LORDOS_ANDROID_KEYS)/$(k))))
    PRODUCT_DEFAULT_DEV_CERTIFICATE := $(LORDOS_ANDROID_KEYS)/releasekey
  else
    $(error lordos-android: user build without LORDOS_ANDROID_SIGNING=target-files|inline; refusing to sign with test keys)
  endif
endif

# LineageOS builds product/media/bootanimation.zip itself; point its module at our crown animation so the
# LineageOS animation can never win over our PRODUCT_COPY_FILES entry.
ifneq ($(wildcard device/lordos/lordos_android_x86_64/media/bootanimation.zip),)
TARGET_BOOTANIMATION := device/lordos/lordos_android_x86_64/media/bootanimation.zip
endif

# microG's spoofing gate ro.lordos.microg (docs/proto/microg-eval.md, M1): its property type and context. The container
# runs without SELinux, so at run time the context only gives the property its "0"/"1" type check; the rule that keeps
# apps from setting it is that lord-droid always writes it at boot (a ro. property is set once).
SYSTEM_EXT_PUBLIC_SEPOLICY_DIRS += device/lordos/lordos_android_x86_64/sepolicy/public
SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += device/lordos/lordos_android_x86_64/sepolicy/private
