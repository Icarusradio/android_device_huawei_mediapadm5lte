#
# Copyright (C) 2024 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# Inherit from those products. Most specific first.
$(call inherit-product, $(LOCAL_PATH)/pre-base.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/aosp_base_telephony.mk)

# Inherit from stanford device
$(call inherit-product, device/huawei/mediapadm5lte/device.mk)

# Inherit some common LineageOS stuff.
$(call inherit-product, vendor/lineage/config/common_full_tablet.mk)

# Device identifier. This must come after all inclusions
PRODUCT_DEVICE := mediapadm5lte
PRODUCT_NAME := lineage_mediapadm5lte
PRODUCT_BRAND := HUAWEI
PRODUCT_MODEL := MediaPad-M5
PRODUCT_MANUFACTURER := HUAWEI

# BuildDesc corresponds to the stock ro.huawei.build.fingerprint.
PRODUCT_BUILD_PROP_OVERRIDES += \
    BuildDesc="CMR-AL09-user 102.0.0 HUAWEICMR-AL09 230-CHN-LGRP1 release-keys" \
    BuildFingerprint=HUAWEI/CMR-AL09/HWCMR09:9/HUAWEICMR-AL09/102.0.0.230C00:user/release-keys
