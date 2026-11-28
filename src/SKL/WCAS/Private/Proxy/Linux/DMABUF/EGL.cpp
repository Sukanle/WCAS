#include <stdlib.h>

#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>
#include <algorithm>

#ifdef _WIN32
#else
#  include <gbm.h>
#  include <fcntl.h>
#  include <unistd.h>
#endif

#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/EGL.h"
#include "SKL/WCAS/Private/NativeBuf/Linux/DMABufDevice.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Vulkan.h"   // trace_capture

#include <fmt/format.h>

#ifdef WCAS_HAVE_EGL

#  include <EGL/egl.h>
#  include <EGL/eglext.h>
#  include <GLES2/gl2.h>
#  include <GLES2/gl2ext.h>

namespace WCAS_IMPL proxy::linux {
namespace {

/// Lazily created EGL display + GLES2 context bound to a GBM device. EGL/GBM
/// state is process-global, so a single instance is shared and serialized.
struct EglDevice {
    native_buf::NativeDevice native;
    int device_fd = -1;   // kept open for the lifetime of a device-platform display
    gbm_device *gbm = nullptr;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    std::string vendor;
    bool have_modifiers = false;
    bool have_external_texture = false;
    bool valid = false;
    std::mutex mutex;

    GLuint yuv_program = 0;
    GLint yuv_position = -1;
    GLint yuv_sampler = -1;

    PFNEGLCREATEIMAGEKHRPROC create_image = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroy_image = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_target_texture = nullptr;
    PFNEGLQUERYDMABUFFORMATSEXTPROC query_formats = nullptr;
    PFNEGLQUERYDMABUFMODIFIERSEXTPROC query_modifiers = nullptr;
};

/// Platform render nodes. The default device still prefers NVIDIA because that
/// is where compressed game surfaces are commonly produced, but every node is
/// addressable by `NativeDevice`.
std::vector<native_buf::NativeDevice> native_device_candidates() {
    std::vector<native_buf::NativeDevice> devices = native_buf::linux::dma_buf_device_provider().enumerate();
    std::stable_partition(devices.begin(), devices.end(), [](const native_buf::NativeDevice &device) {
        return device.vendor_id == 0x10de;   // NVIDIA
    });
    return devices;
}

constexpr uint32_t drm_fourcc(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a))
         | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8)
         | (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16)
         | (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

constexpr uint32_t drm_argb8888 = drm_fourcc('A', 'R', '2', '4');
constexpr uint32_t drm_xrgb8888 = drm_fourcc('X', 'R', '2', '4');
constexpr uint32_t drm_abgr8888 = drm_fourcc('A', 'B', '2', '4');
constexpr uint32_t drm_xbgr8888 = drm_fourcc('X', 'B', '2', '4');
constexpr uint32_t drm_nv12 = drm_fourcc('N', 'V', '1', '2');
constexpr uint32_t drm_nv21 = drm_fourcc('N', 'V', '2', '1');
constexpr uint32_t drm_yuv420 = drm_fourcc('Y', 'U', '1', '2');
constexpr uint32_t drm_yuv422 = drm_fourcc('Y', 'U', '1', '6');
constexpr uint32_t drm_yuv444 = drm_fourcc('Y', 'U', '2', '4');
constexpr uint32_t drm_p010 = drm_fourcc('P', '0', '1', '0');

bool is_rgb_format(uint32_t fourcc) {
    return fourcc == drm_argb8888 || fourcc == drm_xrgb8888 || fourcc == drm_abgr8888 || fourcc == drm_xbgr8888;
}

bool is_yuv_format(uint32_t fourcc) {
    return fourcc == drm_nv12
        || fourcc == drm_nv21
        || fourcc == drm_yuv420
        || fourcc == drm_yuv422
        || fourcc == drm_yuv444
        || fourcc == drm_p010;
}

/// Capabilities are device-global and immutable after EGL init, so cache them
/// per (fourcc, plane count, plane modifiers). This keeps the per-frame decode
/// path off eglQueryDmaBufFormats/Modifiers, including for unsupported layouts.
using CapabilityKey = std::tuple<uint64_t, uint32_t, uint32_t, uint64_t, uint64_t, uint64_t, uint64_t>;

CapabilityKey capability_key(const native_buf::NativeBufDesc &desc) {
    const auto modifier = [&desc](
                              uint32_t plane) { return plane < desc.plane_count ? desc.planes[plane].modifier : 0; };
    return std::make_tuple(
        desc.device.id, desc.native_format, desc.plane_count, modifier(0), modifier(1), modifier(2), modifier(3));
}

std::mutex g_capability_mutex;
std::map<CapabilityKey, EglSurfaceCapability> g_capability_cache;

GLuint compile_shader(GLenum type, const char *source) {
    const GLuint shader = glCreateShader(type);
    if (shader == 0) return 0;
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled != GL_TRUE) {
        char log[1'024]{};
        GLsizei length = 0;
        glGetShaderInfoLog(shader, sizeof(log), &length, log);
        trace_capture(fmt::format("egl backend: shader compile failed: {}", std::string(log, length)));
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint build_yuv_program(GLint &position, GLint &sampler) {
    static constexpr const char *vertex_source = R"(#version 100
attribute vec2 a_pos;
varying vec2 v_uv;
void main() {
    v_uv = a_pos * 0.5 + 0.5;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)";
    static constexpr const char *fragment_source = R"(#version 100
#extension GL_OES_EGL_image_external : require
precision mediump float;
varying vec2 v_uv;
uniform samplerExternalOES u_texture;
void main() {
    gl_FragColor = texture2D(u_texture, v_uv);
}
)";

    const GLuint vertex = compile_shader(GL_VERTEX_SHADER, vertex_source);
    if (vertex == 0) return 0;
    const GLuint fragment = compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    if (fragment == 0) {
        glDeleteShader(vertex);
        return 0;
    }

    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);

    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        char log[1'024]{};
        GLsizei length = 0;
        glGetProgramInfoLog(program, sizeof(log), &length, log);
        trace_capture(fmt::format("egl backend: YUV program link failed: {}", std::string(log, length)));
        glDeleteProgram(program);
        return 0;
    }

    position = glGetAttribLocation(program, "a_pos");
    sampler = glGetUniformLocation(program, "u_texture");
    if (position < 0 || sampler < 0) {
        trace_capture("egl backend: YUV program is missing a_pos/u_texture");
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

/// GBM_BACKEND is process-global; set the NVIDIA backend only while
/// initializing an NVIDIA node and restore the caller's value afterwards.
class GbmBackendGuard {
public:
    explicit GbmBackendGuard(bool nvidia) {
        if (const char *value = ::getenv("GBM_BACKEND"); value != nullptr) {
            _had_value = true;
            _old_value = value;
        }
        if (nvidia && !_had_value) {
            ::setenv("GBM_BACKEND", "nvidia-drm", 1);
            _changed = true;
        }
    }

    ~GbmBackendGuard() {
        if (!_changed) return;
        if (_had_value)
            ::setenv("GBM_BACKEND", _old_value.c_str(), 1);
        else
            ::unsetenv("GBM_BACKEND");
    }

private:
    bool _had_value = false;
    bool _changed = false;
    std::string _old_value;
};

void destroy_egl_device(EglDevice &d) {
    if (d.yuv_program != 0) {
        if (d.display != EGL_NO_DISPLAY && d.context != EGL_NO_CONTEXT) {
            eglMakeCurrent(d.display, d.surface, d.surface, d.context);
            glDeleteProgram(d.yuv_program);
        }
        d.yuv_program = 0;
    }
    if (d.display != EGL_NO_DISPLAY) {
        eglMakeCurrent(d.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (d.context != EGL_NO_CONTEXT) eglDestroyContext(d.display, d.context);
        if (d.surface != EGL_NO_SURFACE) eglDestroySurface(d.display, d.surface);
        eglTerminate(d.display);
    }
    if (d.gbm != nullptr) gbm_device_destroy(d.gbm);
    if (d.device_fd >= 0) ::close(d.device_fd);
    d.gbm = nullptr;
    d.device_fd = -1;
    d.display = EGL_NO_DISPLAY;
    d.context = EGL_NO_CONTEXT;
    d.surface = EGL_NO_SURFACE;
    d.vendor.clear();
    d.have_modifiers = false;
    d.have_external_texture = false;
    d.valid = false;
    d.yuv_position = -1;
    d.yuv_sampler = -1;
    d.create_image = nullptr;
    d.destroy_image = nullptr;
    d.image_target_texture = nullptr;
    d.query_formats = nullptr;
    d.query_modifiers = nullptr;
}

bool initialize_egl_context(EglDevice &d) {
    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
        trace_capture("egl backend: eglBindAPI(EGL_OPENGL_ES_API) failed");
        return false;
    }

    const char *extensions = eglQueryString(d.display, EGL_EXTENSIONS);
    const std::string extension_list = extensions != nullptr ? extensions : "";
    const bool have_dma_buf_import = extension_list.find("EGL_EXT_image_dma_buf_import") != std::string::npos;
    d.have_modifiers = extension_list.find("EGL_EXT_image_dma_buf_import_modifiers") != std::string::npos;
    if (!have_dma_buf_import) {
        trace_capture("egl backend: EGL_EXT_image_dma_buf_import not advertised");
        return false;
    }

    const EGLint config_attribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint config_count = 0;
    if (eglChooseConfig(d.display, config_attribs, &config, 1, &config_count) != EGL_TRUE || config_count == 0) {
        trace_capture("egl backend: eglChooseConfig found no RGBA/ES2 config");
        return false;
    }

    // A 1x1 pbuffer is enough: reading happens from a framebuffer object, not
    // the default surface, and it avoids depending on
    // EGL_KHR_surfaceless_context.
    const EGLint surface_attribs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    d.surface = eglCreatePbufferSurface(d.display, config, surface_attribs);
    if (d.surface == EGL_NO_SURFACE) {
        trace_capture("egl backend: eglCreatePbufferSurface failed");
        return false;
    }

    const EGLint context_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    d.context = eglCreateContext(d.display, config, EGL_NO_CONTEXT, context_attribs);
    if (d.context == EGL_NO_CONTEXT) {
        trace_capture("egl backend: eglCreateContext failed");
        return false;
    }
    if (eglMakeCurrent(d.display, d.surface, d.surface, d.context) != EGL_TRUE) {
        trace_capture("egl backend: eglMakeCurrent failed");
        return false;
    }

    d.create_image = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    d.destroy_image = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    d.image_target_texture =
        reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    if (d.create_image == nullptr || d.destroy_image == nullptr || d.image_target_texture == nullptr) {
        trace_capture("egl backend: EGLImage entry points unavailable");
        return false;
    }

    const char *gl_extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    d.have_external_texture =
        gl_extensions != nullptr && std::strstr(gl_extensions, "GL_OES_EGL_image_external") != nullptr;
    if (d.have_external_texture) {
        d.yuv_program = build_yuv_program(d.yuv_position, d.yuv_sampler);
        if (d.yuv_program == 0) d.have_external_texture = false;
    }

    // Capability query entry points (from EGL_EXT_image_dma_buf_import_modifiers).
    // Optional: without them we cannot pre-check a format/modifier and fall back
    // to attempting the import.
    if (d.have_modifiers) {
        d.query_formats =
            reinterpret_cast<PFNEGLQUERYDMABUFFORMATSEXTPROC>(eglGetProcAddress("eglQueryDmaBufFormatsEXT"));
        d.query_modifiers =
            reinterpret_cast<PFNEGLQUERYDMABUFMODIFIERSEXTPROC>(eglGetProcAddress("eglQueryDmaBufModifiersEXT"));
    }

    trace_capture(fmt::format("egl backend: ready (vendor='{}', modifiers={}, query={}, yuv={})", d.vendor,
        d.have_modifiers ? "yes" : "no", d.query_modifiers != nullptr ? "yes" : "no",
        d.have_external_texture ? "yes" : "no"));
    d.valid = true;
    return true;
}

void initialize_egl_device(EglDevice &d, const native_buf::NativeDevice &device) {
    if (device.path.empty()) return;
    d.native = device;

    GbmBackendGuard gbm_backend(device.vendor_id == 0x10de);

    auto get_platform_display =
        reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));

    // Try EGL_PLATFORM_DEVICE_EXT first (pins the vendor that owns the node),
    // then the GBM platform. A display can initialize but still fail at config
    // or context setup, so both paths need the full context sequence.
    for (int mode = 0; mode < 2; ++mode) {
        int node_fd = ::open(device.path.c_str(), O_RDWR | O_CLOEXEC);
        if (node_fd < 0) continue;

        gbm_device *gbm = nullptr;
        if (mode == 0) {
            if (get_platform_display == nullptr) {
                ::close(node_fd);
                continue;
            }
            d.display = get_platform_display(
                EGL_PLATFORM_DEVICE_EXT, reinterpret_cast<void *>(static_cast<intptr_t>(node_fd)), nullptr);
        } else {
            gbm = gbm_create_device(node_fd);
            if (gbm == nullptr) {
                ::close(node_fd);
                continue;
            }
            if (get_platform_display != nullptr)
                d.display = get_platform_display(EGL_PLATFORM_GBM_KHR, gbm, nullptr);
            else
                d.display = eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(gbm));
        }

        if (d.display == EGL_NO_DISPLAY || eglInitialize(d.display, nullptr, nullptr) != EGL_TRUE) {
            if (d.display != EGL_NO_DISPLAY) eglTerminate(d.display);
            d.display = EGL_NO_DISPLAY;
            if (gbm != nullptr) gbm_device_destroy(gbm);
            ::close(node_fd);
            continue;
        }

        const char *vendor = eglQueryString(d.display, EGL_VENDOR);
        d.vendor = vendor != nullptr ? vendor : "";
        d.device_fd = node_fd;
        d.gbm = gbm;

        if (initialize_egl_context(d)) return;

        // This display path failed; try the other platform path.
        destroy_egl_device(d);
        d.native = device;
    }

    trace_capture("egl backend: eglInitialize failed on every render node");
}

struct EglRegistry {
    std::once_flag candidates_once;
    std::vector<native_buf::NativeDevice> candidates;
    std::mutex mutex;
    std::map<std::string, std::unique_ptr<EglDevice>> devices;

    void ensure_candidates() {
        std::call_once(candidates_once, [this] { candidates = native_device_candidates(); });
    }

    EglDevice *get(const native_buf::NativeDevice &requested) {
        ensure_candidates();
        const native_buf::NativeDevice *device = &requested;
        if (!requested.valid() || requested.path.empty()) {
            if (candidates.empty()) return nullptr;
            device = &candidates.front();
        }

        std::lock_guard<std::mutex> lock(mutex);
        auto it = devices.find(device->path);
        if (it == devices.end()) {
            auto created = std::make_unique<EglDevice>();
            initialize_egl_device(*created, *device);
            it = devices.emplace(device->path, std::move(created)).first;
        }
        return it->second->valid ? it->second.get() : nullptr;
    }

    std::vector<EglDevice *> devices_for(const native_buf::NativeDevice &hint) {
        ensure_candidates();
        std::vector<native_buf::NativeDevice> ordered;
        if (hint.valid()) ordered.push_back(hint);
        for (const auto &candidate : candidates) {
            if (hint.valid() && candidate.path == hint.path) continue;
            ordered.push_back(candidate);
        }

        std::vector<EglDevice *> devices;
        for (const auto &device : ordered) {
            if (EglDevice *initialized = get(device); initialized != nullptr) devices.push_back(initialized);
        }
        return devices;
    }

    EglDevice *default_device() {
        ensure_candidates();
        for (const native_buf::NativeDevice &candidate : candidates) {
            if (EglDevice *device = get(candidate); device != nullptr) return device;
        }
        return nullptr;
    }
};

EglRegistry &egl_registry() {
    static EglRegistry registry;
    return registry;
}

}   // namespace

namespace {

bool import_supported(EglDevice &d, uint32_t fourcc, uint64_t modifier) {
    if (!d.valid) return false;
    // Without the modifiers extension (and its query entry points) we cannot ask
    // the driver, so allow the import to be attempted.
    if (d.query_formats == nullptr || d.query_modifiers == nullptr) return true;

    std::lock_guard<std::mutex> lock(d.mutex);
    EGLint format_count = 0;
    if (d.query_formats(d.display, 0, nullptr, &format_count) != EGL_TRUE || format_count <= 0) return false;
    std::vector<EGLint> formats(format_count);
    if (d.query_formats(d.display, format_count, formats.data(), &format_count) != EGL_TRUE) return false;
    if (std::find(formats.begin(), formats.end(), static_cast<EGLint>(fourcc)) == formats.end()) return false;

    // A linear modifier is implicitly available for any listed format; the driver
    // does not always enumerate modifier 0 explicitly.
    if (modifier == 0) return true;

    EGLint modifier_count = 0;
    if (d.query_modifiers(d.display, static_cast<EGLint>(fourcc), 0, nullptr, nullptr, &modifier_count) != EGL_TRUE
        || modifier_count <= 0)
        return false;
    std::vector<EGLuint64KHR> modifiers(modifier_count);
    if (d.query_modifiers(
            d.display, static_cast<EGLint>(fourcc), modifier_count, modifiers.data(), nullptr, &modifier_count)
        != EGL_TRUE)
        return false;
    return std::find(modifiers.begin(), modifiers.end(), static_cast<EGLuint64KHR>(modifier)) != modifiers.end();
}

}   // namespace

bool egl_dmabuf_available() { return egl_registry().default_device() != nullptr; }

bool egl_dmabuf_import_supported(uint32_t fourcc, uint64_t modifier) {
    EglDevice *device = egl_registry().default_device();
    if (device == nullptr) return false;
    return import_supported(*device, fourcc, modifier);
}

namespace {

EglSurfaceCapability device_capability(EglDevice &d, const native_buf::NativeBufDesc &desc) {
    EglSurfaceCapability capability;
    bool all_planes_dmabuf = true;
    for (uint32_t plane = 0; plane < desc.plane_count; ++plane) {
        if (desc.planes[plane].handle.kind != native_buf::NativeBufKind::DMABuf) {
            all_planes_dmabuf = false;
            break;
        }
    }
    if (!all_planes_dmabuf) return capability;

    if (desc.plane_count == 1 && is_rgb_format(desc.native_format)) {
        capability.import = import_supported(d, desc.native_format, desc.planes[0].modifier);
        capability.sample = capability.import;
        capability.convert = capability.import;
    } else if (desc.plane_count >= 2 && desc.plane_count <= 4 && is_yuv_format(desc.native_format)) {
        bool import = true;
        for (uint32_t plane = 0; plane < desc.plane_count; ++plane)
            import = import && import_supported(d, desc.native_format, desc.planes[plane].modifier);
        capability.import = import;
        capability.sample = import && d.have_external_texture;
        capability.convert = capability.sample && d.yuv_program != 0;
    }
    return capability;
}

EglDevice *select_device(const native_buf::NativeBufDesc &desc) {
    for (EglDevice *device : egl_registry().devices_for(desc.device)) {
        const EglSurfaceCapability capability = device_capability(*device, desc);
        if (capability.import && capability.sample && capability.convert) return device;
    }
    return nullptr;
}

}   // namespace

EglSurfaceCapability egl_dmabuf_surface_capability(const native_buf::NativeBufDesc &desc) {
    EglSurfaceCapability capability;
    if (desc.width == 0 || desc.height == 0 || desc.plane_count == 0 || desc.plane_count > desc.planes.size())
        return capability;

    const auto key = capability_key(desc);
    {
        std::lock_guard<std::mutex> lock(g_capability_mutex);
        if (const auto it = g_capability_cache.find(key); it != g_capability_cache.end()) return it->second;
    }

    bool import_any = false;
    bool sample_any = false;
    bool convert_any = false;
    bool ready = false;
    for (EglDevice *device : egl_registry().devices_for(desc.device)) {
        const EglSurfaceCapability candidate = device_capability(*device, desc);
        import_any = import_any || candidate.import;
        sample_any = sample_any || candidate.sample;
        convert_any = convert_any || candidate.convert;
        ready = ready || (candidate.import && candidate.sample && candidate.convert);
    }

    if (ready) {
        capability.import = true;
        capability.sample = true;
        capability.convert = true;
    } else {
        capability.import = import_any;
        capability.sample = sample_any;
        capability.convert = convert_any;
    }

    {
        std::lock_guard<std::mutex> lock(g_capability_mutex);
        g_capability_cache.emplace(key, capability);
    }
    return capability;
}

bool egl_dmabuf_supported(const native_buf::NativeBufDesc &desc) {
    const EglSurfaceCapability capability = egl_dmabuf_surface_capability(desc);
    return capability.import && capability.sample && capability.convert;
}

optional<std::vector<uint8_t>> read_single(EglDevice &device, int fd, uint32_t width, uint32_t height, uint32_t stride,
    uint64_t modifier, uint32_t fourcc, uint32_t offset);

optional<std::vector<uint8_t>> egl_read_dmabuf(const native_buf::NativeBuf &surface) {
    if (!surface.valid()) return std::nullopt;

    const native_buf::NativeBufDesc &desc = surface.desc();
    EglDevice *selected = select_device(desc);
    if (selected == nullptr) return std::nullopt;

    if (desc.plane_count == 1) {
        const native_buf::NativeBufHandle handle = surface.handle(0);
        if (handle.kind != native_buf::NativeBufKind::DMABuf || handle.value > INT32_MAX) return std::nullopt;
        const native_buf::NativeBufPlane &plane = desc.planes[0];
        return read_single(*selected, static_cast<int>(handle.value), desc.width, desc.height, plane.stride,
            plane.modifier, desc.native_format, plane.offset);
    }

    if (desc.plane_count < 2 || desc.plane_count > 4 || !is_yuv_format(desc.native_format)) {
        trace_capture(fmt::format("egl backend: unsupported multi-plane layout fourcc=0x{:08x} planes={}",
            desc.native_format, desc.plane_count));
        return std::nullopt;
    }

    EglDevice &d = *selected;
    if (!d.have_external_texture || d.yuv_program == 0) return std::nullopt;

    std::array<int, 4> plane_fds{-1, -1, -1, -1};
    for (uint32_t plane = 0; plane < desc.plane_count; ++plane) {
        const native_buf::NativeBufHandle handle = surface.handle(plane);
        if (handle.kind != native_buf::NativeBufKind::DMABuf || handle.value > INT32_MAX) return std::nullopt;
        plane_fds[plane] = static_cast<int>(handle.value);
        if (desc.planes[plane].modifier != 0 && !d.have_modifiers) {
            trace_capture(fmt::format("egl backend: plane {} modifier 0x{:016x} but no modifier import extension",
                plane, desc.planes[plane].modifier));
            return std::nullopt;
        }
    }

    std::lock_guard<std::mutex> lock(d.mutex);
    eglMakeCurrent(d.display, d.surface, d.surface, d.context);

    std::vector<EGLint> attribs;
    attribs.push_back(EGL_WIDTH);
    attribs.push_back(static_cast<EGLint>(desc.width));
    attribs.push_back(EGL_HEIGHT);
    attribs.push_back(static_cast<EGLint>(desc.height));
    attribs.push_back(EGL_LINUX_DRM_FOURCC_EXT);
    attribs.push_back(static_cast<EGLint>(desc.native_format));

    const auto add_plane = [&](uint32_t index) {
        const EGLint fd_attr[] = {
            EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE3_FD_EXT};
        const EGLint offset_attr[] = {EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT,
            EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT};
        const EGLint pitch_attr[] = {EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
            EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT};
        const EGLint modifier_lo_attr[] = {EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
            EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT};
        const EGLint modifier_hi_attr[] = {EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT,
            EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT};
        const native_buf::NativeBufPlane &plane = desc.planes[index];
        attribs.push_back(fd_attr[index]);
        attribs.push_back(plane_fds[index]);
        attribs.push_back(offset_attr[index]);
        attribs.push_back(static_cast<EGLint>(plane.offset));
        attribs.push_back(pitch_attr[index]);
        attribs.push_back(static_cast<EGLint>(plane.stride));
        if (d.have_modifiers) {
            attribs.push_back(modifier_lo_attr[index]);
            attribs.push_back(static_cast<EGLint>(plane.modifier & 0xffffffffULL));
            attribs.push_back(modifier_hi_attr[index]);
            attribs.push_back(static_cast<EGLint>(plane.modifier >> 32));
        }
    };
    for (uint32_t plane = 0; plane < desc.plane_count; ++plane)
        add_plane(plane);
    attribs.push_back(EGL_NONE);

    const EGLImageKHR image = d.create_image(d.display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attribs.data());
    if (image == EGL_NO_IMAGE_KHR) {
        trace_capture(
            fmt::format("egl backend: YUV eglCreateImageKHR failed for {}x{} fourcc=0x{:08x} planes={} "
                        "(EGL error 0x{:x})",
                desc.width, desc.height, desc.native_format, desc.plane_count, eglGetError()));
        return std::nullopt;
    }

    GLuint external_texture = 0;
    GLuint framebuffer = 0;
    GLuint framebuffer_texture = 0;
    optional<std::vector<uint8_t>> result;

    while (glGetError() != GL_NO_ERROR) {}
    glGenTextures(1, &external_texture);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, external_texture);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    d.image_target_texture(GL_TEXTURE_EXTERNAL_OES, image);

    glGenTextures(1, &framebuffer_texture);
    glBindTexture(GL_TEXTURE_2D, framebuffer_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height), 0,
        GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, framebuffer_texture, 0);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        trace_capture("egl backend: YUV framebuffer is incomplete");
    } else {
        glViewport(0, 0, static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height));
        glUseProgram(d.yuv_program);
        glUniform1i(d.yuv_sampler, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, external_texture);

        static const GLfloat quad[] = {-1.0F, -1.0F, 1.0F, -1.0F, -1.0F, 1.0F, 1.0F, 1.0F};
        glVertexAttribPointer(static_cast<GLuint>(d.yuv_position), 2, GL_FLOAT, GL_FALSE, 0, quad);
        glEnableVertexAttribArray(static_cast<GLuint>(d.yuv_position));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisableVertexAttribArray(static_cast<GLuint>(d.yuv_position));

        const size_t row_bytes = static_cast<size_t>(desc.width) * 4U;
        std::vector<uint8_t> readback(row_bytes * static_cast<size_t>(desc.height));
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height), GL_RGBA,
            GL_UNSIGNED_BYTE, readback.data());
        if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
            trace_capture(fmt::format("egl backend: YUV glReadPixels failed (GL error 0x{:x})", error));
        } else {
            result = std::move(readback);
        }
        glUseProgram(0);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (framebuffer != 0) glDeleteFramebuffers(1, &framebuffer);
    if (framebuffer_texture != 0) glDeleteTextures(1, &framebuffer_texture);
    if (external_texture != 0) glDeleteTextures(1, &external_texture);
    d.destroy_image(d.display, image);
    return result;
}

optional<std::vector<uint8_t>> read_single(EglDevice &d, int fd, uint32_t width, uint32_t height, uint32_t stride,
    uint64_t modifier, uint32_t fourcc, uint32_t offset) {
    if (fd < 0 || width == 0 || height == 0) return std::nullopt;

    std::lock_guard<std::mutex> lock(d.mutex);
    // The GL context is per-thread state; rebind in case another thread changed
    // it. (The mutex serializes imports, so this is cheap and correct.)
    eglMakeCurrent(d.display, d.surface, d.surface, d.context);

    std::vector<EGLint> attribs;
    attribs.push_back(EGL_WIDTH);
    attribs.push_back(static_cast<EGLint>(width));
    attribs.push_back(EGL_HEIGHT);
    attribs.push_back(static_cast<EGLint>(height));
    attribs.push_back(EGL_LINUX_DRM_FOURCC_EXT);
    attribs.push_back(static_cast<EGLint>(fourcc));
    attribs.push_back(EGL_DMA_BUF_PLANE0_FD_EXT);
    attribs.push_back(fd);
    attribs.push_back(EGL_DMA_BUF_PLANE0_OFFSET_EXT);
    attribs.push_back(static_cast<EGLint>(offset));
    attribs.push_back(EGL_DMA_BUF_PLANE0_PITCH_EXT);
    attribs.push_back(static_cast<EGLint>(stride));
    if (d.have_modifiers) {
        attribs.push_back(EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT);
        attribs.push_back(static_cast<EGLint>(modifier & 0xffffffffULL));
        attribs.push_back(EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT);
        attribs.push_back(static_cast<EGLint>(modifier >> 32));
    } else if (modifier != 0) {
        trace_capture(
            fmt::format("egl backend: non-linear modifier 0x{:016x} but no modifier import extension", modifier));
        return std::nullopt;
    }
    attribs.push_back(EGL_NONE);

    const EGLImageKHR image = d.create_image(d.display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attribs.data());
    if (image == EGL_NO_IMAGE_KHR) {
        trace_capture(
            fmt::format("egl backend: eglCreateImageKHR failed for {}x{} fourcc=0x{:08x} modifier=0x{:016x} "
                        "(EGL error 0x{:x})",
                width, height, fourcc, modifier, eglGetError()));
        return std::nullopt;
    }

    GLuint texture = 0;
    GLuint framebuffer = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    d.image_target_texture(GL_TEXTURE_2D, image);

    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);

    optional<std::vector<uint8_t>> result;
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        trace_capture("egl backend: imported texture is not framebuffer-complete");
    } else {
        const size_t row_bytes = static_cast<size_t>(width) * 4U;
        std::vector<uint8_t> readback(row_bytes * height);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE,
            readback.data());
        if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
            trace_capture(fmt::format("egl backend: glReadPixels failed (GL error 0x{:x})", error));
        } else {
            // No extra flip: an EGLImage imported from a DMA-BUF exposes the
            // buffer's first row as GL texel row 0, so glReadPixels already
            // returns the image top-to-bottom (flipping here inverted it).
            result = std::move(readback);
        }
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (framebuffer != 0) glDeleteFramebuffers(1, &framebuffer);
    if (texture != 0) glDeleteTextures(1, &texture);
    d.destroy_image(d.display, image);
    return result;
}

optional<std::vector<uint8_t>> egl_read_dmabuf(
    int fd, uint32_t width, uint32_t height, uint32_t stride, uint64_t modifier, uint32_t fourcc, uint32_t offset) {
    EglDevice *device = egl_registry().default_device();
    if (device == nullptr) return std::nullopt;
    return read_single(*device, fd, width, height, stride, modifier, fourcc, offset);
}

}   // namespace proxy::linux
#else   // !WCAS_HAVE_EGL

namespace WCAS_IMPL proxy::linux {

EglSurfaceCapability egl_dmabuf_surface_capability(const native_buf::NativeBufDesc &desc) {
    (void)desc;
    return {};
}

bool egl_dmabuf_supported(const native_buf::NativeBufDesc &desc) {
    (void)desc;
    return false;
}

bool egl_dmabuf_available() { return false; }

bool egl_dmabuf_import_supported(uint32_t fourcc, uint64_t modifier) {
    (void)fourcc;
    (void)modifier;
    return false;
}

optional<std::vector<uint8_t>> egl_read_dmabuf(const native_buf::NativeBuf &surface) {
    (void)surface;
    return std::nullopt;
}

optional<std::vector<uint8_t>> egl_read_dmabuf(
    int fd, uint32_t width, uint32_t height, uint32_t stride, uint64_t modifier, uint32_t fourcc, uint32_t offset) {
    (void)fd;
    (void)width;
    (void)height;
    (void)stride;
    (void)modifier;
    (void)fourcc;
    (void)offset;
    return std::nullopt;
}

}   // namespace proxy::linux
#endif
