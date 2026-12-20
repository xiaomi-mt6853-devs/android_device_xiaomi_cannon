/*
 * Copyright (C) 2019 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "vibrator-impl/Vibrator.h"

#include <android-base/logging.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

static constexpr char activate_node[] = "/sys/devices/platform/haptic_pwm/activate";
static constexpr char duration_node[] = "/sys/devices/platform/haptic_pwm/duration";

template <typename T>
static void set(const std::string& path, const T& value) {
    std::ofstream file(path);
    file << value;
}

static constexpr int32_t COMPOSE_DELAY_MAX_MS = 1000;
static constexpr int32_t COMPOSE_SIZE_MAX = 256;

// The driver picks one of its short waveforms from the requested duration.
static constexpr int32_t TAP_LIGHT_MS = 10;
static constexpr int32_t TAP_MEDIUM_MS = 30;
static constexpr int32_t TAP_STRONG_MS = 50;

// The driver ignores activate until the previous tap has fully stopped.
static constexpr int32_t TAP_SETTLE_MS = 10;

// Gap between the two taps of DOUBLE_CLICK, as in config_doubleClickVibePattern.
static constexpr int32_t DOUBLE_CLICK_GAP_MS = 100;

// Minimum gap after the previous tap before a light-only composition plays.
static constexpr int32_t LIGHT_TAP_MIN_GAP_MS = 100;

static int32_t lighterTap(int32_t tapMs) {
    return tapMs == TAP_STRONG_MS ? TAP_MEDIUM_MS : TAP_LIGHT_MS;
}

// Short waveforms play to their end regardless of the requested duration.
static int32_t tapLengthMs(int32_t tapMs) {
    switch (tapMs) {
        case TAP_LIGHT_MS:
            return 16;
        case TAP_MEDIUM_MS:
            return 26;
        case TAP_STRONG_MS:
            return 41;
        default:
            return 0;
    }
}

// Returns the tap for a primitive, 0 for NOOP or -1 if unsupported.
static int32_t primitiveTap(CompositePrimitive primitive) {
    switch (primitive) {
        case CompositePrimitive::NOOP:
            return 0;
        case CompositePrimitive::LIGHT_TICK:
        case CompositePrimitive::LOW_TICK:
            return TAP_LIGHT_MS;
        case CompositePrimitive::CLICK:
            return TAP_MEDIUM_MS;
        case CompositePrimitive::THUD:
            return TAP_STRONG_MS;
        default:
            return -1;
    }
}

bool Vibrator::dispatchVibrate(int32_t timeoutMs,
                               const std::shared_ptr<IVibratorCallback>& callback) {
    uint64_t id;
    {
        std::lock_guard lock(mMutex);
        if (mIsVibrating) {
            // Already vibrating, ignore new request.
            return false;
        }
        mVibrationCallback = std::shared_ptr<IVibratorCallback>(callback);
        mIsVibrating = true;
        id = ++mVibrationId;
    }
    // Note that thread lambdas aren't using implicit capture [=], to avoid capturing "this",
    // which may be asynchronously destructed.
    std::thread([timeoutMs, callback, id, sharedThis = this->ref<Vibrator>()] {
        LOG(VERBOSE) << "Starting delayed callback on another thread";
        std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));

        if (sharedThis) {
            std::shared_ptr<IVibratorCallback> vibrationCallback;
            {
                std::lock_guard lock(sharedThis->mMutex);
                if (sharedThis->mVibrationId != id) {
                    // Cancelled and superseded by a newer vibration.
                    return;
                }
                sharedThis->mIsVibrating = false;
                if (sharedThis->mVibrationCallback == callback) {
                    vibrationCallback = std::move(sharedThis->mVibrationCallback);
                    // make sure any delayed call will not trigger this again.
                    sharedThis->mVibrationCallback = nullptr;
                }
            }
            if (vibrationCallback) {
                LOG(VERBOSE) << "Notifying callback onComplete";
                if (!vibrationCallback->onComplete().isOk()) {
                    LOG(ERROR) << "Failed to call onComplete";
                }
            }
        }
    }).detach();
    return true;
}

int32_t Vibrator::playTaps(const std::vector<Tap>& taps,
                           const std::shared_ptr<IVibratorCallback>& callback) {
    std::vector<Tap> sequence = taps;
    int32_t totalMs = 0;
    bool played = false;
    for (auto& tap : sequence) {
        if (tap.durationMs > 0) {
            if (played) {
                tap.delayMs = std::max(tap.delayMs, TAP_SETTLE_MS);
            }
            played = true;
        }
        totalMs += tap.delayMs + tapLengthMs(tap.durationMs);
    }

    if (!dispatchVibrate(totalMs, callback)) {
        return totalMs;
    }

    uint64_t id;
    {
        std::lock_guard lock(mMutex);
        id = mVibrationId;
    }
    std::thread([sequence, id, sharedThis = this->ref<Vibrator>()] {
        for (const auto& tap : sequence) {
            std::this_thread::sleep_for(std::chrono::milliseconds(tap.delayMs));
            {
                std::lock_guard lock(sharedThis->mMutex);
                if (!sharedThis->mIsVibrating || sharedThis->mVibrationId != id) {
                    return;
                }
            }
            if (tap.durationMs > 0) {
                auto length = std::chrono::milliseconds(tapLengthMs(tap.durationMs));
                {
                    std::lock_guard lock(sharedThis->mMutex);
                    sharedThis->mLastTapEnd = std::chrono::steady_clock::now() + length;
                }
                set(duration_node, tap.durationMs);
                set(activate_node, 1);
                std::this_thread::sleep_for(length);
            }
        }
    }).detach();
    return totalMs;
}

ndk::ScopedAStatus Vibrator::getCapabilities(int32_t* _aidl_return) {
    LOG(VERBOSE) << "Vibrator reporting capabilities";
    *_aidl_return = IVibrator::CAP_ON_CALLBACK | IVibrator::CAP_PERFORM_CALLBACK |
                    IVibrator::CAP_COMPOSE_EFFECTS;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    LOG(VERBOSE) << "Vibrator off";
    set(activate_node, 0);
    std::shared_ptr<IVibratorCallback> callback;
    {
        std::lock_guard lock(mMutex);
        callback = std::move(mVibrationCallback);
        mIsVibrating = false;
        // make sure any delayed call will not trigger this again.
        mVibrationCallback = nullptr;
    }
    if (callback) {
        std::thread([callback] {
            LOG(VERBOSE) << "Notifying callback onComplete";
            if (!callback->onComplete().isOk()) {
                LOG(ERROR) << "Failed to call onComplete";
            }
        }).detach();
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    LOG(VERBOSE) << "Vibrator on for timeoutMs: " << timeoutMs;
    set(duration_node, timeoutMs);
    set(activate_node, 1);
    dispatchVibrate(timeoutMs, callback);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::perform(Effect effect, EffectStrength strength,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    LOG(VERBOSE) << "Vibrator perform";
    int32_t timeMs;

    switch (effect) {
        case Effect::TEXTURE_TICK:
            timeMs = TAP_LIGHT_MS;
            break;
        case Effect::CLICK:
        case Effect::DOUBLE_CLICK:
        case Effect::TICK:
        case Effect::POP:
            timeMs = TAP_MEDIUM_MS;
            break;
        case Effect::HEAVY_CLICK:
        case Effect::THUD:
            timeMs = TAP_STRONG_MS;
            break;
        default:
            return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }

    switch (strength) {
        case EffectStrength::LIGHT:
            timeMs = lighterTap(timeMs);
            break;
        case EffectStrength::MEDIUM:
        case EffectStrength::STRONG:
            break;
        default:
            return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }

    if (effect == Effect::DOUBLE_CLICK) {
        *_aidl_return = playTaps({{0, timeMs}, {DOUBLE_CLICK_GAP_MS, timeMs}}, callback);
    } else {
        *_aidl_return = playTaps({{0, timeMs}}, callback);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::performVendorEffect(
        const VendorEffect& /*effect*/, const std::shared_ptr<IVibratorCallback>& /*callback*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    *_aidl_return = {
            Effect::CLICK, Effect::DOUBLE_CLICK, Effect::TICK, Effect::TEXTURE_TICK,
            Effect::HEAVY_CLICK, Effect::THUD, Effect::POP,
    };
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setAmplitude(float /*amplitude*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::setExternalControl(bool /*enabled*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getCompositionDelayMax(int32_t* maxDelayMs) {
    *maxDelayMs = COMPOSE_DELAY_MAX_MS;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getCompositionSizeMax(int32_t* maxSize) {
    *maxSize = COMPOSE_SIZE_MAX;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedPrimitives(std::vector<CompositePrimitive>* supported) {
    *supported = {
            CompositePrimitive::NOOP,       CompositePrimitive::CLICK,
            CompositePrimitive::THUD,       CompositePrimitive::LIGHT_TICK,
            CompositePrimitive::LOW_TICK,
    };
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getPrimitiveDuration(CompositePrimitive primitive,
                                                  int32_t* durationMs) {
    int32_t tapMs = primitiveTap(primitive);
    if (tapMs < 0) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    *durationMs = tapLengthMs(tapMs);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::compose(const std::vector<CompositeEffect>& composite,
                                     const std::shared_ptr<IVibratorCallback>& callback) {
    if (composite.size() > COMPOSE_SIZE_MAX) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }

    std::vector<Tap> taps;
    for (auto& e : composite) {
        if (e.delayMs < 0 || e.delayMs > COMPOSE_DELAY_MAX_MS) {
            return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
        if (e.scale < 0.0f || e.scale > 1.0f) {
            return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
        int32_t tapMs = primitiveTap(e.primitive);
        if (tapMs < 0) {
            return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        }
        if (e.scale == 0.0f) {
            tapMs = 0;
        } else if (tapMs > 0 && e.scale < 0.75f) {
            tapMs = lighterTap(tapMs);
        }
        if (tapMs > 0 && e.delayMs == 0 && !taps.empty() && taps.back().durationMs > 0) {
            // Back-to-back primitives blend into one texture, keep the strongest tap.
            taps.back().durationMs = std::max(taps.back().durationMs, tapMs);
            continue;
        }
        taps.push_back({e.delayMs, tapMs});
    }

    // Drag textures arrive faster than the light tap can be told apart, so drop light-only
    // compositions that follow another tap too closely.
    bool lightOnly = std::all_of(taps.begin(), taps.end(), [](const Tap& tap) {
                         return tap.durationMs == 0 || tap.durationMs == TAP_LIGHT_MS;
                     }) &&
                     std::any_of(taps.begin(), taps.end(), [](const Tap& tap) {
                         return tap.durationMs == TAP_LIGHT_MS;
                     });
    if (lightOnly) {
        std::lock_guard lock(mMutex);
        if (std::chrono::steady_clock::now() - mLastTapEnd <
            std::chrono::milliseconds(LIGHT_TAP_MIN_GAP_MS)) {
            taps.clear();
        }
    }

    playTaps(taps, callback);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedAlwaysOnEffects(std::vector<Effect>* /*_aidl_return*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::alwaysOnEnable(int32_t /*id*/, Effect /*effect*/,
                                            EffectStrength /*strength*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::alwaysOnDisable(int32_t /*id*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getResonantFrequency(float* /*resonantFreqHz*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getQFactor(float* /*qFactor*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getFrequencyResolution(float* /*freqResolutionHz*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getFrequencyMinimum(float* /*freqMinimumHz*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getBandwidthAmplitudeMap(std::vector<float>* /*_aidl_return*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getPwlePrimitiveDurationMax(int32_t* /*durationMs*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getPwleCompositionSizeMax(int32_t* /*maxSize*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getSupportedBraking(std::vector<Braking>* /*supported*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::composePwle(const std::vector<PrimitivePwle>& /*composite*/,
                                         const std::shared_ptr<IVibratorCallback>& /*callback*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getFrequencyToOutputAccelerationMap(
        std::vector<FrequencyAccelerationMapEntry>* /*_aidl_return*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getPwleV2PrimitiveDurationMaxMillis(int32_t* /*maxDurationMs*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getPwleV2PrimitiveDurationMinMillis(int32_t* /*minDurationMs*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::getPwleV2CompositionSizeMax(int32_t* /*maxSize*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ndk::ScopedAStatus Vibrator::composePwleV2(const CompositePwleV2& /*composite*/,
                                           const std::shared_ptr<IVibratorCallback>& /*callback*/) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace vibrator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
