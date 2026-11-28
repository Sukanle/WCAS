#include "common.h"
#include "scene.h"

#include <SDL3/SDL.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <memory>

namespace demo {
namespace {

template<typename T>
void release(T *&object) {
    if (object != nullptr) {
        object->Release();
        object = nullptr;
    }
}

const char *kHlsl = R"(
cbuffer Scene : register(b0) {
    float4x4 mvp;
    float4x4 model;
    float4 camera_pos;
    float4 light_dir;
    float4 light_params;
};

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float3 color : COLOR;
};

struct VSOutput {
    float4 position : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 color : TEXCOORD2;
};

VSOutput VSMain(VSInput input) {
    VSOutput output;
    float4 world = mul(model, float4(input.position, 1.0));
    output.position = mul(mvp, float4(input.position, 1.0));
    output.world = world.xyz;
    output.normal = mul((float3x3)model, input.normal);
    output.color = input.color;
    return output;
}

float4 PSMain(VSOutput input) : SV_TARGET {
    float3 N = normalize(input.normal);
    float3 L = normalize(camera_pos.xyz - input.world);
    float diffuse = saturate(dot(N, L));

    float3 V = normalize(camera_pos.xyz - input.world);
    float3 R = reflect(-L, N);
    float specular = pow(saturate(dot(V, R)), 32.0);

    float dist = length(camera_pos.xyz - input.world);
    float attenuation = 1.0 / (1.0 + 0.09 * dist + 0.032 * dist * dist);

    float3 to_fragment = normalize(input.world - camera_pos.xyz);
    float theta = dot(to_fragment, normalize(light_dir.xyz));
    float spot = smoothstep(light_params.y, light_params.x, theta);

    float3 ambient = 0.08 * input.color;
    float3 lit = (diffuse + specular * 0.35) * spot * attenuation * input.color;
    return float4(ambient + lit, 1.0);
}
)";

class D3D11Renderer final : public Renderer {
public:
    explicit D3D11Renderer(Window &window)
        : _window(window) {}
    ~D3D11Renderer() override;

    bool init() override;
    void resize(int width, int height) override;
    void draw(const RenderFrame &frame) override;
    void present() override;

private:
    bool create_targets();
    void destroy_targets();

    Window &_window;
    int _width = 0;
    int _height = 0;

    ID3D11Device *_device = nullptr;
    ID3D11DeviceContext *_context = nullptr;
    IDXGISwapChain *_swapchain = nullptr;
    ID3D11RenderTargetView *_rtv = nullptr;
    ID3D11Texture2D *_depth = nullptr;
    ID3D11DepthStencilView *_dsv = nullptr;
    ID3D11VertexShader *_vs = nullptr;
    ID3D11PixelShader *_ps = nullptr;
    ID3D11InputLayout *_layout = nullptr;
    ID3D11RasterizerState *_raster = nullptr;
    ID3D11Buffer *_vb = nullptr;
    ID3D11Buffer *_ib = nullptr;
    ID3D11Buffer *_cb = nullptr;
};

D3D11Renderer::~D3D11Renderer() {
    release(_cb);
    release(_ib);
    release(_vb);
    release(_raster);
    release(_layout);
    release(_ps);
    release(_vs);
    destroy_targets();
    release(_swapchain);
    release(_context);
    release(_device);
}

bool D3D11Renderer::init() {
    SDL_Window *sdl = static_cast<SDL_Window *>(_window.native_handle());
    SDL_PropertiesID props = SDL_GetWindowProperties(sdl);
    HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (hwnd == nullptr) {
        std::fprintf(stderr, "D3D11: no HWND\n");
        return false;
    }

    _width = _window.width();
    _height = _window.height();

    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Width = static_cast<UINT>(_width);
    desc.BufferDesc.Height = static_cast<UINT>(_height);
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
    D3D_FEATURE_LEVEL level{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
        D3D11_SDK_VERSION, &desc, &_swapchain, &_device, &level, &_context);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11CreateDeviceAndSwapChain failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }

    if (!create_targets()) {
        std::fprintf(stderr, "D3D11: swapchain render targets failed\n");
        return false;
    }

    ID3DBlob *vs_code = nullptr;
    ID3DBlob *ps_code = nullptr;
    ID3DBlob *errors = nullptr;
    if (FAILED(D3DCompile(
            kHlsl, std::strlen(kHlsl), "scene.hlsl", nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vs_code, &errors))) {
        std::fprintf(stderr, "D3D11 VS compile failed: %s\n",
            errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        release(errors);
        return false;
    }
    if (FAILED(D3DCompile(
            kHlsl, std::strlen(kHlsl), "scene.hlsl", nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &ps_code, &errors))) {
        std::fprintf(stderr, "D3D11 PS compile failed: %s\n",
            errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        release(errors);
        release(vs_code);
        return false;
    }
    release(errors);

    hr = _device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), nullptr, &_vs);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: CreateVertexShader failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        release(vs_code);
        release(ps_code);
        return false;
    }
    hr = _device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(), nullptr, &_ps);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: CreatePixelShader failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        release(vs_code);
        release(ps_code);
        return false;
    }

    D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,                 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {  "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 3 * sizeof(float), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {   "COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 6 * sizeof(float), D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    hr = _device->CreateInputLayout(elements, 3, vs_code->GetBufferPointer(), vs_code->GetBufferSize(), &_layout);
    release(vs_code);
    release(ps_code);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: CreateInputLayout failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }

    // D3D11 defaults to back-face culling, unlike the GL/VK/D3D12 demos which
    // draw both sides. Keep the same two-sided behavior here.
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    hr = _device->CreateRasterizerState(&raster, &_raster);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: CreateRasterizerState failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }
    _context->RSSetState(_raster);

    const Mesh &mesh = scene_mesh();
    D3D11_BUFFER_DESC buffer{};
    buffer.Usage = D3D11_USAGE_IMMUTABLE;
    buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    buffer.ByteWidth = static_cast<UINT>(mesh.vertices.size() * sizeof(Vertex));
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = mesh.vertices.data();
    hr = _device->CreateBuffer(&buffer, &data, &_vb);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: vertex buffer failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }

    buffer.BindFlags = D3D11_BIND_INDEX_BUFFER;
    buffer.ByteWidth = static_cast<UINT>(mesh.indices.size() * sizeof(uint16_t));
    data.pSysMem = mesh.indices.data();
    hr = _device->CreateBuffer(&buffer, &data, &_ib);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: index buffer failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }

    buffer.Usage = D3D11_USAGE_DYNAMIC;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    buffer.ByteWidth = sizeof(Uniforms);
    data.pSysMem = nullptr;
    hr = _device->CreateBuffer(&buffer, nullptr, &_cb);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: constant buffer failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }

    D3D11_VIEWPORT viewport{0, 0, static_cast<float>(_width), static_cast<float>(_height), 0, 1};
    _context->RSSetViewports(1, &viewport);
    return true;
}

bool D3D11Renderer::create_targets() {
    ID3D11Texture2D *backbuffer = nullptr;
    HRESULT hr = _swapchain->GetBuffer(0, IID_ID3D11Texture2D, reinterpret_cast<void **>(&backbuffer));
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: GetBuffer failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }
    hr = _device->CreateRenderTargetView(backbuffer, nullptr, &_rtv);
    release(backbuffer);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: CreateRenderTargetView failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }

    D3D11_TEXTURE2D_DESC depth{};
    depth.Width = static_cast<UINT>(_width);
    depth.Height = static_cast<UINT>(_height);
    depth.MipLevels = 1;
    depth.ArraySize = 1;
    depth.Format = DXGI_FORMAT_D32_FLOAT;
    depth.SampleDesc.Count = 1;
    depth.Usage = D3D11_USAGE_DEFAULT;
    depth.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    hr = _device->CreateTexture2D(&depth, nullptr, &_depth);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: depth texture failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }
    hr = _device->CreateDepthStencilView(_depth, nullptr, &_dsv);
    if (FAILED(hr)) {
        std::fprintf(stderr, "D3D11: CreateDepthStencilView failed: 0x%08lx\n", static_cast<unsigned long>(hr));
        return false;
    }
    return true;
}

void D3D11Renderer::destroy_targets() {
    release(_dsv);
    release(_depth);
    release(_rtv);
}

void D3D11Renderer::resize(int width, int height) {
    if (_swapchain == nullptr || width <= 0 || height <= 0) return;
    _width = width;
    _height = height;
    _context->OMSetRenderTargets(0, nullptr, nullptr);
    destroy_targets();
    _swapchain->ResizeBuffers(0, static_cast<UINT>(_width), static_cast<UINT>(_height), DXGI_FORMAT_UNKNOWN, 0);
    create_targets();
    D3D11_VIEWPORT viewport{0, 0, static_cast<float>(_width), static_cast<float>(_height), 0, 1};
    _context->RSSetViewports(1, &viewport);
}

void D3D11Renderer::draw(const RenderFrame &frame) {
    const float clear[4] = {frame.clear.x, frame.clear.y, frame.clear.z, 1.0f};
    _context->ClearRenderTargetView(_rtv, clear);
    _context->ClearDepthStencilView(_dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    _context->OMSetRenderTargets(1, &_rtv, _dsv);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(_context->Map(_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &frame.uniforms, sizeof(Uniforms));
        _context->Unmap(_cb, 0);
    }

    const UINT stride = sizeof(Vertex);
    const UINT offset = 0;
    _context->IASetInputLayout(_layout);
    _context->IASetVertexBuffers(0, 1, &_vb, &stride, &offset);
    _context->IASetIndexBuffer(_ib, DXGI_FORMAT_R16_UINT, 0);
    _context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    _context->VSSetShader(_vs, nullptr, 0);
    _context->VSSetConstantBuffers(0, 1, &_cb);
    _context->PSSetShader(_ps, nullptr, 0);
    _context->PSSetConstantBuffers(0, 1, &_cb);
    _context->DrawIndexed(static_cast<UINT>(scene_mesh().indices.size()), 0, 0);
}

void D3D11Renderer::present() {
    if (_swapchain != nullptr) _swapchain->Present(1, 0);
}

}   // namespace

std::unique_ptr<Renderer> create_d3d11_renderer(Window &window) { return std::make_unique<D3D11Renderer>(window); }

std::unique_ptr<Renderer> create_renderer(Api api, Window &window) {
    if (api != Api::D3D11) return nullptr;
    return create_d3d11_renderer(window);
}

}   // namespace demo
