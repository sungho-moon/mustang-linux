#ifndef HYBRIS_CONFIG_H
#define HYBRIS_CONFIG_H

#define WANT_ARCH_ARM64 1
#define WANT_LINKER_Q 1
#define HAS_ANDROID_10_0_0 1
#define HAS_ANDROID_11_0_0 1
#define DEFAULT_HYBRIS_LINKER "q"
#define DEFAULT_HYBRIS_LD_LIBRARY_PATH "/opt/mustang-android/vendor/lib64/hw:/opt/mustang-android/vendor/lib64/egl:/opt/mustang-android/vendor/lib64:/opt/mustang-android/system/lib64:/opt/mustang-android/apex/com.android.runtime/lib64/bionic"
#define LINKER_PLUGIN_DIR "/opt/mustang-android/hybris/lib/libhybris/linker"
#define NO_RUNTIME_PROPERTY_CACHE 1

#endif
