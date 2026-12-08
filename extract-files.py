#!/usr/bin/env -S PYTHONPATH=../../../tools/extract-utils python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

import struct
from os import path

from extract_utils.fixups_blob import (
    blob_fixup,
    blob_fixups_user_type,
)
from extract_utils.main import (
    ExtractUtils,
    ExtractUtilsModule,
)

def ath10k_firmware_container(ctx, file, file_path, *args, **kwargs):
    """Wrap the stock QCA9377 firmware in an ath10k firmware container.

    The firmware image and its OTP image are kept byte for byte; the
    container only adds what ath10k needs to know about them: a version
    name, the features (ignore the OTP result as linux-firmware does, and
    management frame protection, which this firmware handles), and the
    WMI and HTT interfaces (TLV). The OTP image is extracted first, as
    firmware-sdio-5-otp.bin in the same folder.
    """
    with open(file_path, 'rb') as f:
        image = f.read()
    otp_path = path.join(path.dirname(file_path), 'firmware-sdio-5-otp.bin')
    with open(otp_path, 'rb') as f:
        otp = f.read()

    features = (1 << 7) | (1 << 12)  # IGNORE_OTP_RESULT, MFP_SUPPORT
    ies = [
        (0, b'SM-T580-T580XXS5CTK1-qwlan30'),  # FW_VERSION
        (1, struct.pack('<I', 0)),  # TIMESTAMP
        (2, features.to_bytes(2, 'little')),  # FEATURES
        (3, image),  # FW_IMAGE
        (4, otp),  # OTP_IMAGE
        (5, struct.pack('<I', 4)),  # WMI_OP_VERSION: TLV
        (6, struct.pack('<I', 3)),  # HTT_OP_VERSION: TLV
    ]
    container = bytearray(b'QCA-ATH10K\0\0')
    for ie_type, data in ies:
        container += struct.pack('<II', ie_type, len(data))
        container += data + b'\0' * (-len(data) % 4)

    with open(file_path, 'wb') as f:
        f.write(container)


blob_fixups: blob_fixups_user_type = {
    # gpsd does not start with SSLv3_client_method or android.hidl.base@1.0.
    # libicuuc (absent from vendor) and libgui are linked but unused.
    'vendor/bin/hw/gpsd': blob_fixup()
        .binary_regex_replace(b'SSLv3_client_method', b'SSLv23_method\x00\x00\x00\x00\x00\x00')
        .remove_needed('android.hidl.base@1.0.so')
        .remove_needed('libicuuc.so')
        .remove_needed('libgui.so')
        .binary_regex_replace(b'/data/system/gps/', b'/data/vendor/gps/'),
    # The SONAME is gps.samsungT0EVOLight64android.so; Soong wants the file name
    'vendor/lib64/hw/gps.default.so': blob_fixup()
        .fix_soname()
        .binary_regex_replace(b'/data/system/gps/', b'/data/vendor/gps/'),
    'vendor/firmware/ath10k/QCA9377/hw1.0/firmware-sdio-5.bin': blob_fixup()
        .call(ath10k_firmware_container, need_tmp_dir=False),
}  # fmt: skip

module = ExtractUtilsModule(
    'gtaxlwifi',
    'samsung',
    blob_fixups=blob_fixups,
)

if __name__ == '__main__':
    utils = ExtractUtils.device(module)
    utils.run()
