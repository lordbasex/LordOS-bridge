LOCAL_PATH := $(call my-dir)

# LordOSSlim installs nothing; it overrides (removes from the image) every package a desktop
# container does not need. docs/ANDROID-IMAGE.md §4 gives the reason for each one and how to re-add it
# (delete the name here and rebuild). Names were checked against LineageOS 23.2's installed-files.txt (2026-12-07); check them again
# when the base moves to 24.
include $(CLEAR_VARS)
LOCAL_MODULE := LordOSSlim
LOCAL_MODULE_CLASS := APPS
LOCAL_MODULE_TAGS := optional
LOCAL_UNINSTALLABLE_MODULE := true
LOCAL_CERTIFICATE := PRESIGNED
LOCAL_SRC_FILES := /dev/null
LOCAL_OVERRIDES_PACKAGES := \
    Dialer Contacts Messaging messaging Stk CellBroadcastReceiver CellBroadcastReceiverModule \
    CarrierConfig EmergencyInfo SimAppDialog CarrierDefaultApp CallLogBackup \
    Bluetooth BluetoothMidiService \
    NfcNci Tag \
    Gallery2 Glimpse Eleven Music Recorder Jelly Etar Calendar Aperture Camera2 AudioFX Updater \
    Trebuchet Launcher3 Launcher3QuickStep \
    LiveWallpapersPicker LiveWallpapers MagicSmokeWallpapers ThemePicker WallpaperPicker2 \
    PrintSpooler PrintRecommendationService BuiltInPrintService \
    LatinIME LineageCustomizer \
    Profiles Seedvault Backgrounds \
    SpareParts Terminal \
    DeskClock ExactCalculator Twelve Camelot PhotoTable BasicDreams EasterEgg \
    WaydroidUpdater DeviceAsWebcam AvatarPicker \
    DeviceDiagnostics SimpleSettingsConfig SimpleDeviceConfig
include $(BUILD_PREBUILT)

include $(call all-makefiles-under,$(LOCAL_PATH)/apps)

# Waydroid's device Android.mk includes its module makefiles (RemovePackages, which device.mk puts in
# PRODUCT_PACKAGES) only for TARGET_DEVICE waydroid_*; ours is lordos_android_x86_64, so include them here.
# (Its arm-only symlink rules do not apply to x86_64.)
include $(call all-makefiles-under,device/waydroid/waydroid)
