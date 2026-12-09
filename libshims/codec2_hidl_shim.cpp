/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "libcodec2_hidl_shim"

#include <dlfcn.h>

#include <list>
#include <memory>

#include <android/hardware/media/c2/1.0/types.h>
#include <log/log.h>

class C2Work;

namespace android::hardware::media::c2::V1_0::utils {

using ObjcpyFn = bool (*)(std::list<std::unique_ptr<C2Work>>*, const WorkBundle&);

/*
 * CCodecBufferChannel::queueDummyWork() queues a work without any worklets
 * to c2.mtk.* decoders after the pipeline was idle. The stock MTK decoder
 * dereferences work->worklets.front() unconditionally in C2MtkVdec::process()
 * and crashes, so reject such bundles before they reach the component. The
 * framework ignores the result of the dummy queue.
 */
bool objcpy(std::list<std::unique_ptr<C2Work>>* d, const WorkBundle& s) {
    static const ObjcpyFn real = reinterpret_cast<ObjcpyFn>(dlsym(
            RTLD_NEXT,
            "_ZN7android8hardware5media2c24V1_05utils6objcpyEPNSt3__14listINS5_10unique_ptrI6C2Work"
            "NS5_14default_deleteIS8_EEEENS5_9allocatorISB_EEEERKNS3_10WorkBundleE"));
    LOG_ALWAYS_FATAL_IF(real == nullptr, "Failed to find objcpy(): %s", dlerror());

    if (s.works.size() != 0) {
        bool hasWorklets = false;
        for (const Work& work : s.works) {
            if (work.worklets.size() != 0) {
                hasWorklets = true;
                break;
            }
        }
        if (!hasWorklets) {
            ALOGV("Dropping work bundle without worklets");
            return false;
        }
    }

    return real(d, s);
}

}  // namespace android::hardware::media::c2::V1_0::utils
