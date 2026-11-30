# The Widevine HAL is installed at its stock preavs path (teecd only accepts
# that /proc/<pid>/cmdline), which is outside the vendor/bin/* fs_config rule,
# so mark it executable explicitly.
[vendor/preavs/bin/hw/android.hardware.drm@1.1-service.widevine]
mode: 0755
user: AID_ROOT
group: AID_SHELL
caps: 0
