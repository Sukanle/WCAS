#pragma once

#include "SKL/WCAS/Private/Config.h"

#include "SKL/WCAS/Private/NativeBuf/NativeBuf.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Decoder.h"

namespace WCAS_IMPL proxy::linux {

/// Adapt the legacy single-plane descriptor into the generic native model.
///
/// The legacy descriptor has no colour metadata and carries exactly one plane,
/// so the result is `plane_count == 1` with unknown colour space/range/siting.
/// The fd stays borrowed by the caller.
[[nodiscard]] result<native_buf::NativeBufDesc> to_native_desc(const DMABufDescriptor &descriptor);

/// Adapt a native buffer descriptor back to the legacy ABIX descriptor.
///
/// The current `DMABufDecoder` method table only carries one fd/offset/stride,
/// so multi-plane surfaces cannot be represented yet and are rejected with
/// `feature_not_implemented` instead of silently using plane 0.
[[nodiscard]] result<DMABufDescriptor> to_legacy_desc(const native_buf::NativeBufDesc &desc);

/// Decode a native buffer through the existing single-plane decoder entry
/// point. The buffer keeps ownership of its fds for the whole call.
[[nodiscard]] result<DMABufDecoded> decode_native(const native_buf::NativeBuf &surface);

/// Capture a native buffer into the unified BGR image. Multi-plane surfaces are
/// rejected until the EGL/Vulkan conversion pipeline lands. When successful,
/// `backend` receives `vulkan`/`egl`/`cpu`.
[[nodiscard]] bool capture_native(const native_buf::NativeBuf &surface, cv::Mat &out, std::string *backend = nullptr);

}   // namespace proxy::linux
