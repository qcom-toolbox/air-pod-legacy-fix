# 32-bit armv7, iOS 7–10 (BTServer). Old iOS 9.3 SDK + modern clang.
TARGET := iphone:clang:9.3:7.0
ARCHS = armv7
INSTALL_TARGET_PROCESSES = BTServer

include $(THEOS)/makefiles/common.mk

TWEAK_NAME = PodRevive
PodRevive_FILES = Tweak.c
# -marm: modern ld drops the Thumb bit on armv7 entry points , so compile in ARM mode
PodRevive_CFLAGS = -fno-modules -Wno-deprecated-module-dot-map -marm
# iOS 9.3 SDK stubs lack these; they resolve from libSystem at runtime
PodRevive_LDFLAGS = -Wl,-U,_memcpy -Wl,-U,_memcmp -Wl,-U,_memset -Wl,-U,_memmove -Wl,-U,_strcmp -Wl,-U,_strlen -Wl,-U,_strcspn
PodRevive_LOGOS_DEFAULT_GENERATOR = internal

include $(THEOS_MAKE_PATH)/tweak.mk
