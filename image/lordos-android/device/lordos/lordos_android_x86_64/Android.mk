LOCAL_PATH := $(call my-dir)

# LordOSSlim installs nothing; it overrides (removes from the image) every package a desktop
# container does not need. docs/ANDROID-IMAGE.md §4 gives the reason for each one and how to re-add it
# (delete the name here and rebuild). Names are LineageOS 20 module names; check them against
# `m nothing; out/.../module-info.json` when the base moves to 24.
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
    SpareParts Terminal
include $(BUILD_PREBUILT)

include $(call all-makefiles-under,$(LOCAL_PATH)/apps)
