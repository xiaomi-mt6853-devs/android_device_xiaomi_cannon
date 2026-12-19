#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

# Patches for AudioALSAStreamManager::setVoiceVolume(float) at 0x222790
#
# [A] Apply the voice volume to the call's output device instead of the first
#     playback stream's, which stays on the earpiece during speaker calls.

TEXT_VADDR_TO_OFFSET = 0x1000

PATCHES = [
    # Patch [A]: Replace old dead instructions with NOP too to help navigating in a dissasembler
    (0x2228d8, [
        0xe595004c,  # ldr   r0, [r5, #0x4c]   ; mStreamOutVector.size()
        0xe3500000,  # cmp   r0, #0
        0x0a00001a,  # beq   0x222950
        0xe5950048,  # ldr   r0, [r5, #0x48]
        0xe5900004,  # ldr   r0, [r0, #0x4]    ; mStreamOutVector.valueAt(0)
        0xe5901000,  # ldr   r1, [r0]
        0xe5911080,  # ldr   r1, [r1, #0x80]
        0xe12fff31,  # blx   r1                ; getStreamAttribute()
        0xe590601c,  # ldr   r6, [r0, #0x1c]   ; devices = output_devices
    ], [
        0xeb0108b0,  # bl    0x264ba0          ; AudioALSASpeechPhoneCallController::getInstance()
        0xebfd100b,  # bl    0x166910          ; getOutputDevice()
        0xe1a06000,  # mov   r6, r0            ; devices
        0xea00001a,  # b     0x222954
        0xe320f000,  # nop
        0xe320f000,  # nop
        0xe320f000,  # nop
        0xe320f000,  # nop
        0xe320f000,  # nop
    ]),
]


def to_bytes(words):
    return b''.join(w.to_bytes(4, 'little') for w in words)


def blob_fixup(ctx, file, file_path, *args, **kwargs):
    with open(file_path, 'rb+') as f:
        data = bytearray(f.read())

        for vaddr, original, patched in PATCHES:
            offset = vaddr - TEXT_VADDR_TO_OFFSET
            original = to_bytes(original)
            patched = to_bytes(patched)

            if data[offset:offset + len(original)] != original:
                raise ValueError(f'{file.dst}: unexpected code at {vaddr:#x}')

            data[offset:offset + len(patched)] = patched

        f.seek(0)
        f.write(data)
