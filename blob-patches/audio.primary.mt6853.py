#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

# Patches for AudioALSAStreamManager::setVoiceVolume(float) at 0x222790
#
# [A] Apply the voice volume to the call's output device instead of the first
#     playback stream's, which stays on the earpiece during speaker calls.
#     Also convert the volume to a speech DSP level, round(volume * 7).
# [B] Set the speech DSP level with setVolumeIndex() before the gain. Only the
#     volumeIndex parameter set it before so the previous device's level stayed.
#     The second call status check is dropped, as this is only reached in calls.
# [C] Outside of calls, store the level for the next call instead of only
#     logging because AudioPolicy doesn't resend an unchanged volume at call start.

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
        0xeeb10a0c,  # vmov.f32 s0, #7.0
        0xee280a00,  # vmul.f32 s0, s16, s0    ; volume * 7
        0xeebd0a40,  # vcvtr.s32.f32 s0, s0    ; round to nearest
        0xee10aa10,  # vmov  r10, s0           ; index
        0xea000016,  # b     0x222954
        0xe320f000,  # nop
    ]),
    # Patch [B]
    (0x222978, [
        0xe59500a4,  # ldr   r0, [r5, #0xa4]   ; mSpeechPhoneCallController
        0xe59570b0,  # ldr   r7, [r5, #0xb0]   ; mAudioALSAVolumeController
        0xe5901000,  # ldr   r1, [r0]
        0xe5911090,  # ldr   r1, [r1, #0x90]
        0xe12fff31,  # blx   r1                ; getCallStatus()
        0xe3500000,  # cmp   r0, #0
        0xe5970000,  # ldr   r0, [r7]
        0xe3a02002,  # mov   r2, #2            ; AUDIO_MODE_IN_CALL
        0x059520bc,  # ldreq r2, [r5, #0xbc]   ; mAudioMode
        0xe5905018,  # ldr   r5, [r0, #0x18]
        0xe1a00007,  # mov   r0, r7
        0xe1a01004,  # mov   r1, r4            ; volume
        0xe1a03006,  # mov   r3, r6            ; devices
        0xe12fff35,  # blx   r5                ; setVoiceVolume(volume, mode, devices)
    ], [
        0xe1a00005,  # mov   r0, r5            ; this
        0xe3a01000,  # mov   r1, #0            ; AUDIO_STREAM_VOICE_CALL
        0xe1a02006,  # mov   r2, r6            ; devices
        0xe1a0300a,  # mov   r3, r10           ; index
        0xeb0111ec,  # bl    0x267140          ; setVolumeIndex()
        0xe59500b0,  # ldr   r0, [r5, #0xb0]   ; mAudioALSAVolumeController
        0xe590c000,  # ldr   r12, [r0]
        0xe59cc018,  # ldr   r12, [r12, #0x18]
        0xe1a01004,  # mov   r1, r4            ; volume
        0xe3a02002,  # mov   r2, #2            ; AUDIO_MODE_IN_CALL
        0xe1a03006,  # mov   r3, r6            ; devices
        0xe12fff3c,  # blx   r12               ; setVoiceVolume(volume, mode, devices)
        0xe320f000,  # nop
        0xe320f000,  # nop
    ]),
    # Patch [C]
    (0x22292c, [
        0xe59f112c,  # ldr   r1, [pc, #0x12c]
        0xe59f212c,  # ldr   r2, [pc, #0x12c]
        0xe59f312c,  # ldr   r3, [pc, #0x12c]
        0xe3a00003,  # mov   r0, #3            ; ANDROID_LOG_DEBUG
        0xe08f1001,  # add   r1, pc, r1        ; "AudioALSAStreamManager"
        0xe08f2002,  # add   r2, pc, r2        ; "%s() current mode is not in phone call, ignore it"
        0xe08f3003,  # add   r3, pc, r3        ; "setVoiceVolume"
        0xeb010000,  # bl    0x262950          ; __android_log_print()
        0xea00001b,  # b     0x2229c0          ; unlock and return
    ], [
        0xeeb10a0c,  # vmov.f32 s0, #7.0
        0xee280a00,  # vmul.f32 s0, s16, s0    ; volume * 7
        0xeebd0a40,  # vcvtr.s32.f32 s0, s0    ; round to nearest
        0xee103a10,  # vmov  r3, s0            ; index
        0xe1a00005,  # mov   r0, r5            ; this
        0xe3a01000,  # mov   r1, #0            ; AUDIO_STREAM_VOICE_CALL
        0xe3a02000,  # mov   r2, #0            ; device, unused outside of calls
        0xeb0111fc,  # bl    0x267140          ; setVolumeIndex()
        0xea00001b,  # b     0x2229c0          ; unlock and return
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
