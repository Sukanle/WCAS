#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include <array>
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

#include <fmt/format.h>

#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/EGL.h"
#include "SKL/WCAS/Private/NativeBuf/Linux/DMABufDevice.h"
#include "SKL/WCAS/Private/Proxy/Linux/DMABUF/Vulkan.h"   // trace_capture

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

    /// Explicit-matrix path: each plane is imported as a single-plane texture
    /// (R8/RG88/R16/RG32) and the YUV->RGB matrix runs in the fragment shader.
    GLuint color_program = 0;
    GLint color_position = -1;
    GLint color_plane0 = -1;
    GLint color_plane1 = -1;
    GLint color_plane2 = -1;
    GLint color_matrix = -1;
    GLint color_chroma_offset = -1;
    GLint color_three_plane = -1;
    GLint color_nv21 = -1;
    GLint color_ten_bit = -1;
    GLint color_full_range = -1;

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
using CapabilityKey =
    std::tuple<uint64_t, uint32_t, uint32_t, uint64_t, uint64_t, uint64_t, uint64_t, uint32_t, uint32_t, uint32_t>;

CapabilityKey capability_key(const native_buf::NativeBufDesc &desc) {
    const auto modifier = [&desc](
                              uint32_t plane) { return plane < desc.plane_count ? desc.planes[plane].modifier : 0; };
    return std::make_tuple(desc.device.id, desc.native_format, desc.plane_count, modifier(0), modifier(1), modifier(2),
        modifier(3), static_cast<uint32_t>(desc.color_space), static_cast<uint32_t>(desc.color_range),
        static_cast<uint32_t>(desc.chroma_siting));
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

/// Fragment shader for the explicit-matrix path. Two layouts are supported by
/// the same program:
///   - three separate planes (I420 / YUV422 / YUV444), and
///   - one luma plane plus an interleaved chroma plane (NV12 / NV21 / P010).
/// The matrices and range constants match `Yuv.cpp` so the GPU and CPU paths
/// produce the same pixels.
GLuint build_color_program(EglDevice &d) {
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
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
varying vec2 v_uv;
uniform samplerExternalOES u_plane0;
uniform samplerExternalOES u_plane1;
uniform samplerExternalOES u_plane2;
uniform mat3 u_matrix;
uniform vec2 u_chroma_offset;
uniform int u_three_plane;
uniform int u_nv21;
uniform int u_ten_bit;
uniform int u_full_range;
void main() {
    float y = texture2D(u_plane0, v_uv).r;
    float u;
    float v;
    if (u_three_plane == 1) {
        u = texture2D(u_plane1, v_uv + u_chroma_offset).r;
        v = texture2D(u_plane2, v_uv + u_chroma_offset).r;
    } else {
        vec4 chroma = texture2D(u_plane1, v_uv + u_chroma_offset);
        if (u_nv21 == 1) {
            v = chroma.r;
            u = chroma.g;
        } else {
            u = chroma.r;
            v = chroma.g;
        }
    }
    float yy;
    float uu;
    float vv;
    if (u_ten_bit == 1) {
        if (u_full_range == 1) {
            yy = y;
            uu = u - 0.5;
            vv = v - 0.5;
        } else {
            yy = (y - 64.0 / 1023.0) * (1023.0 / 876.0);
            uu = (u - 512.0 / 1023.0) * (1023.0 / 896.0);
            vv = (v - 512.0 / 1023.0) * (1023.0 / 896.0);
        }
    } else {
        if (u_full_range == 1) {
            yy = y;
            uu = u - 0.5;
            vv = v - 0.5;
        } else {
            yy = (y - 16.0 / 255.0) * (255.0 / 219.0);
            uu = (u - 128.0 / 255.0) * (255.0 / 224.0);
            vv = (v - 128.0 / 255.0) * (255.0 / 224.0);
        }
    }
    vec3 rgb = u_matrix * vec3(yy, uu, vv);
    gl_FragColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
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
        trace_capture(fmt::format("egl backend: colour program link failed: {}", std::string(log, length)));
        glDeleteProgram(program);
        return 0;
    }

    d.color_position = glGetAttribLocation(program, "a_pos");
    d.color_plane0 = glGetUniformLocation(program, "u_plane0");
    d.color_plane1 = glGetUniformLocation(program, "u_plane1");
    d.color_plane2 = glGetUniformLocation(program, "u_plane2");
    d.color_matrix = glGetUniformLocation(program, "u_matrix");
    d.color_chroma_offset = glGetUniformLocation(program, "u_chroma_offset");
    d.color_three_plane = glGetUniformLocation(program, "u_three_plane");
    d.color_nv21 = glGetUniformLocation(program, "u_nv21");
    d.color_ten_bit = glGetUniformLocation(program, "u_ten_bit");
    d.color_full_range = glGetUniformLocation(program, "u_full_range");
    if (d.color_position < 0
        || d.color_plane0 < 0
        || d.color_plane1 < 0
        || d.color_plane2 < 0
        || d.color_matrix < 0
        || d.color_chroma_offset < 0
        || d.color_three_plane < 0
        || d.color_nv21 < 0
        || d.color_ten_bit < 0
        || d.color_full_range < 0) {
        trace_capture("egl backend: colour program is missing a uniform");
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
    if (d.color_program != 0) {
        if (d.display != EGL_NO_DISPLAY && d.context != EGL_NO_CONTEXT) {
            eglMakeCurrent(d.display, d.surface, d.surface, d.context);
            glDeleteProgram(d.color_program);
        }
        d.color_program = 0;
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
    d.color_position = -1;
    d.color_plane0 = -1;
    d.color_plane1 = -1;
    d.color_plane2 = -1;
    d.color_matrix = -1;
    d.color_chroma_offset = -1;
    d.color_three_plane = -1;
    d.color_nv21 = -1;
    d.color_ten_bit = -1;
    d.color_full_range = -1;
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
    d.have_external_texture = gl_extensions != nullptr && strstr(gl_extensions, "GL_OES_EGL_image_external") != nullptr;
    if (d.have_external_texture) {
        d.yuv_program = build_yuv_program(d.yuv_position, d.yuv_sampler);
        if (d.yuv_program == 0) d.have_external_texture = false;
    }
    if (d.have_external_texture) d.color_program = build_color_program(d);

    // Capability query entry points (from EGL_EXT_image_dma_buf_import_modifiers).
    // Optional: without them we cannot pre-check a format/modifier and fall back
    // to attempting the import.
    if (d.have_modifiers) {
        d.query_formats =
            reinterpret_cast<PFNEGLQUERYDMABUFFORMATSEXTPROC>(eglGetProcAddress("eglQueryDmaBufFormatsEXT"));
        d.query_modifiers =
            reinterpret_cast<PFNEGLQUERYDMABUFMODIFIERSEXTPROC>(eglGetProcAddress("eglQueryDmaBufModifiersEXT"));
    }

    trace_capture(fmt::format("egl backend: ready (vendor='{}', modifiers={}, query={}, yuv={}, explicit={})", d.vendor,
        d.have_modifiers ? "yes" : "no", d.query_modifiers != nullptr ? "yes" : "no",
        d.have_external_texture ? "yes" : "no", d.color_program != 0 ? "yes" : "no"));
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

constexpr uint32_t drm_r8 = drm_fourcc('R', '8', ' ', ' ');
constexpr uint32_t drm_rg88 = drm_fourcc('R', 'G', '8', '8');
constexpr uint32_t drm_r16 = drm_fourcc('R', '1', '6', ' ');
constexpr uint32_t drm_rg1616 = drm_fourcc('R', 'G', '3', '2');

/// Per-plane import description for the explicit-matrix path. Each entry names
/// the single-plane fourcc used to import one plane as a GL external texture.
struct ExplicitPlan {
    uint32_t plane_count = 0;
    std::array<uint32_t, 3> fourcc{};
    std::array<uint32_t, 3> width{};
    std::array<uint32_t, 3> height{};
    uint32_t chroma_width = 0;
    uint32_t chroma_height = 0;
    bool three_plane = false;
    bool nv21 = false;
    bool ten_bit = false;
    bool midpoint = false;
    bool subsample_x = false;
    bool subsample_y = false;
};

bool explicit_matrix_known(native_buf::NativeBufColorSpace space) {
    return space == native_buf::NativeBufColorSpace::Bt601
        || space == native_buf::NativeBufColorSpace::Bt709
        || space == native_buf::NativeBufColorSpace::Bt2020;
}

struct MatrixCoefficients {
    float rv;
    float gu;
    float gv;
    float bu;
};

MatrixCoefficients explicit_matrix(native_buf::NativeBufColorSpace space) {
    switch (space) {
        case native_buf::NativeBufColorSpace::Bt601:   return {1.402F, -0.344136F, -0.714136F, 1.772F};
        case native_buf::NativeBufColorSpace::Bt709:   return {1.5748F, -0.187324F, -0.468124F, 1.8556F};
        case native_buf::NativeBufColorSpace::Bt2020:  return {1.4746F, -0.164553F, -0.571353F, 1.8814F};
        case native_buf::NativeBufColorSpace::Unknown: break;
    }
    return {0.0F, 0.0F, 0.0F, 0.0F};
}

/// Resolve the single-plane formats and dimensions needed to sample every
/// plane directly. Requires known matrix/range (and chroma siting for
/// subsampled formats) and a device that advertises each plane fourcc. The
/// whole explicit path is optional: callers fall back to the driver's external
/// texture conversion when this returns false.
bool build_explicit_plan(
    EglDevice &d, const native_buf::NativeBufDesc &desc, ExplicitPlan &plan, bool require_metadata = true) {
    if (d.color_program == 0 || desc.plane_count == 0) return false;
    if (require_metadata
        && (!explicit_matrix_known(desc.color_space) || desc.color_range == native_buf::NativeBufColorRange::Unknown))
        return false;

    const uint32_t width = desc.width;
    const uint32_t height = desc.height;
    const uint32_t half_width = (width + 1U) / 2U;
    const uint32_t half_height = (height + 1U) / 2U;

    const auto add = [&](uint32_t index, uint32_t fourcc, uint32_t plane_width, uint32_t plane_height) {
        if (!import_supported(d, fourcc, desc.planes[index].modifier)) return false;
        plan.fourcc[index] = fourcc;
        plan.width[index] = plane_width;
        plan.height[index] = plane_height;
        return true;
    };

    switch (desc.native_format) {
        case drm_nv12:
        case drm_nv21:
            if (desc.plane_count != 2) return false;
            if (!add(0, drm_r8, width, height) || !add(1, drm_rg88, half_width, half_height)) return false;
            plan.plane_count = 2;
            plan.nv21 = desc.native_format == drm_nv21;
            plan.chroma_width = half_width;
            plan.chroma_height = half_height;
            plan.subsample_x = true;
            plan.subsample_y = true;
            break;
        case drm_yuv420:
            if (desc.plane_count != 3) return false;
            if (!add(0, drm_r8, width, height)
                || !add(1, drm_r8, half_width, half_height)
                || !add(2, drm_r8, half_width, half_height))
                return false;
            plan.plane_count = 3;
            plan.three_plane = true;
            plan.chroma_width = half_width;
            plan.chroma_height = half_height;
            plan.subsample_x = true;
            plan.subsample_y = true;
            break;
        case drm_yuv422:
            if (desc.plane_count != 3) return false;
            if (!add(0, drm_r8, width, height)
                || !add(1, drm_r8, half_width, height)
                || !add(2, drm_r8, half_width, height))
                return false;
            plan.plane_count = 3;
            plan.three_plane = true;
            plan.chroma_width = half_width;
            plan.chroma_height = height;
            plan.subsample_x = true;
            break;
        case drm_yuv444:
            if (desc.plane_count != 3) return false;
            if (!add(0, drm_r8, width, height) || !add(1, drm_r8, width, height) || !add(2, drm_r8, width, height))
                return false;
            plan.plane_count = 3;
            plan.three_plane = true;
            plan.chroma_width = width;
            plan.chroma_height = height;
            break;
        case drm_p010:
            if (desc.plane_count != 2) return false;
            if (!add(0, drm_r16, width, height) || !add(1, drm_rg1616, half_width, half_height)) return false;
            plan.plane_count = 2;
            plan.ten_bit = true;
            plan.chroma_width = half_width;
            plan.chroma_height = half_height;
            plan.subsample_x = true;
            plan.subsample_y = true;
            break;
        default: return false;
    }

    if (require_metadata
        && (plan.subsample_x || plan.subsample_y)
        && desc.chroma_siting == native_buf::NativeBufChromaSiting::Unknown)
        return false;
    plan.midpoint = desc.chroma_siting == native_buf::NativeBufChromaSiting::Midpoint;
    return true;
}

EGLImageKHR create_plane_image(
    EglDevice &d, int fd, uint32_t width, uint32_t height, const native_buf::NativeBufPlane &plane, uint32_t fourcc) {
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
    attribs.push_back(static_cast<EGLint>(plane.offset));
    attribs.push_back(EGL_DMA_BUF_PLANE0_PITCH_EXT);
    attribs.push_back(static_cast<EGLint>(plane.stride));
    if (d.have_modifiers) {
        attribs.push_back(EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT);
        attribs.push_back(static_cast<EGLint>(plane.modifier & 0xffffffffULL));
        attribs.push_back(EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT);
        attribs.push_back(static_cast<EGLint>(plane.modifier >> 32));
    } else if (plane.modifier != 0) {
        return EGL_NO_IMAGE_KHR;
    }
    attribs.push_back(EGL_NONE);
    return d.create_image(d.display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attribs.data());
}

/// Import every plane as a single-plane GL external texture and run the
/// matrix/range conversion in `color_program`. The caller must hold `d.mutex`.
optional<std::vector<uint8_t>> read_explicit(
    EglDevice &d, const native_buf::NativeBuf &surface, const ExplicitPlan &plan, const std::array<int, 4> &plane_fds) {
    const native_buf::NativeBufDesc &desc = surface.desc();
    eglMakeCurrent(d.display, d.surface, d.surface, d.context);
    while (glGetError() != GL_NO_ERROR) {}

    std::array<EGLImageKHR, 3> images{EGL_NO_IMAGE_KHR, EGL_NO_IMAGE_KHR, EGL_NO_IMAGE_KHR};
    std::array<GLuint, 3> textures{0, 0, 0};
    GLuint framebuffer = 0;
    GLuint framebuffer_texture = 0;
    optional<std::vector<uint8_t>> result;

    const auto cleanup = [&] {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (framebuffer != 0) glDeleteFramebuffers(1, &framebuffer);
        if (framebuffer_texture != 0) glDeleteTextures(1, &framebuffer_texture);
        for (uint32_t plane = 0; plane < 3; ++plane) {
            if (textures[plane] != 0) glDeleteTextures(1, &textures[plane]);
            if (images[plane] != EGL_NO_IMAGE_KHR) d.destroy_image(d.display, images[plane]);
        }
    };

    for (uint32_t plane = 0; plane < plan.plane_count; ++plane) {
        images[plane] = create_plane_image(
            d, plane_fds[plane], plan.width[plane], plan.height[plane], desc.planes[plane], plan.fourcc[plane]);
        if (images[plane] == EGL_NO_IMAGE_KHR) {
            trace_capture(
                fmt::format("egl backend: explicit plane {} import failed (fourcc=0x{:08x}, EGL error 0x{:x})", plane,
                    plan.fourcc[plane], eglGetError()));
            cleanup();
            return std::nullopt;
        }
        glGenTextures(1, &textures[plane]);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, textures[plane]);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        d.image_target_texture(GL_TEXTURE_EXTERNAL_OES, images[plane]);
        if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
            trace_capture(
                fmt::format("egl backend: explicit plane {} texture bind failed (GL error 0x{:x})", plane, error));
            cleanup();
            return std::nullopt;
        }
    }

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
        trace_capture("egl backend: explicit colour framebuffer is incomplete");
        cleanup();
        return std::nullopt;
    }

    glViewport(0, 0, static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height));
    glUseProgram(d.color_program);
    for (uint32_t plane = 0; plane < plan.plane_count; ++plane) {
        glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + plane));
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, textures[plane]);
    }
    glUniform1i(d.color_plane0, 0);
    glUniform1i(d.color_plane1, 1);
    glUniform1i(d.color_plane2, 2);

    const MatrixCoefficients coefficients = explicit_matrix(desc.color_space);
    const GLfloat matrix[9] = {
        1.0F, 1.0F, 1.0F, 0.0F, coefficients.gu, coefficients.bu, coefficients.rv, coefficients.gv, 0.0F};
    glUniformMatrix3fv(d.color_matrix, 1, GL_FALSE, matrix);

    GLfloat offset_x = 0.0F;
    GLfloat offset_y = 0.0F;
    if (plan.midpoint) {
        if (plan.subsample_x && plan.chroma_width > 0) offset_x = -0.5F / static_cast<GLfloat>(plan.chroma_width);
        if (plan.subsample_y && plan.chroma_height > 0) offset_y = -0.5F / static_cast<GLfloat>(plan.chroma_height);
    }
    glUniform2f(d.color_chroma_offset, offset_x, offset_y);
    glUniform1i(d.color_three_plane, plan.three_plane ? 1 : 0);
    glUniform1i(d.color_nv21, plan.nv21 ? 1 : 0);
    glUniform1i(d.color_ten_bit, plan.ten_bit ? 1 : 0);
    glUniform1i(d.color_full_range, desc.color_range == native_buf::NativeBufColorRange::Full ? 1 : 0);

    static const GLfloat quad[] = {-1.0F, -1.0F, 1.0F, -1.0F, -1.0F, 1.0F, 1.0F, 1.0F};
    glVertexAttribPointer(static_cast<GLuint>(d.color_position), 2, GL_FLOAT, GL_FALSE, 0, quad);
    glEnableVertexAttribArray(static_cast<GLuint>(d.color_position));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(static_cast<GLuint>(d.color_position));

    const size_t row_bytes = static_cast<size_t>(desc.width) * 4U;
    std::vector<uint8_t> readback(row_bytes * static_cast<size_t>(desc.height));
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height), GL_RGBA, GL_UNSIGNED_BYTE,
        readback.data());
    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        trace_capture(fmt::format("egl backend: explicit colour glReadPixels failed (GL error 0x{:x})", error));
    } else {
        result = std::move(readback);
    }
    glUseProgram(0);
    cleanup();
    return result;
}

}   // namespace

bool egl_dmabuf_available() { return egl_registry().default_device() != nullptr; }

bool egl_dmabuf_explicit_supported(const native_buf::NativeBufDesc &desc) {
    if (desc.plane_count < 2 || desc.plane_count > 4 || !is_yuv_format(desc.native_format)) return false;
    for (EglDevice *device : egl_registry().devices_for(desc.device)) {
        ExplicitPlan plan;
        if (build_explicit_plan(*device, desc, plan)) return true;
    }
    return false;
}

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
        bool combined_import = true;
        for (uint32_t plane = 0; plane < desc.plane_count; ++plane)
            combined_import = combined_import && import_supported(d, desc.native_format, desc.planes[plane].modifier);
        // Two independent conversion routes: the driver's external texture, or
        // the explicit shader that imports each plane separately. The explicit
        // route can work even when the combined YUV format is not advertised
        // (for example NVIDIA does not list YUV422/YUV444 as DMA-BUF formats).
        ExplicitPlan plan;
        const bool explicit_formats = build_explicit_plan(d, desc, plan, false);
        const bool explicit_ready = explicit_formats
                                 && explicit_matrix_known(desc.color_space)
                                 && desc.color_range != native_buf::NativeBufColorRange::Unknown
                                 && (!(plan.subsample_x || plan.subsample_y)
                                     || desc.chroma_siting != native_buf::NativeBufChromaSiting::Unknown);
        capability.import = combined_import || explicit_formats;
        capability.sample = combined_import && d.have_external_texture || explicit_formats;
        capability.convert = (combined_import && d.have_external_texture && d.yuv_program != 0) || explicit_ready;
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

    // Prefer the explicit shader when the client declared colour metadata and
    // every plane can be imported as its own single-plane texture. The driver's
    // external-texture conversion stays as the fallback for compressed layouts
    // or surfaces without metadata.
    ExplicitPlan explicit_plan;
    const bool explicit_ready = build_explicit_plan(d, desc, explicit_plan);
    if (!explicit_ready && (!d.have_external_texture || d.yuv_program == 0)) return std::nullopt;

    std::lock_guard<std::mutex> lock(d.mutex);
    eglMakeCurrent(d.display, d.surface, d.surface, d.context);

    if (explicit_ready) {
        if (auto image = read_explicit(d, surface, explicit_plan, plane_fds); image.has_value()) {
            trace_capture(fmt::format("egl backend: explicit colour matrix | {}x{} fourcc=0x{:08x} planes={}",
                desc.width, desc.height, desc.native_format, desc.plane_count));
            return image;
        }
        trace_capture("egl backend: explicit colour matrix failed, falling back to driver conversion");
        if (!d.have_external_texture || d.yuv_program == 0) return std::nullopt;
    }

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

bool egl_dmabuf_explicit_supported(const native_buf::NativeBufDesc &desc) {
    (void)desc;
    return false;
}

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
