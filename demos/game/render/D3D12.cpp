#include "common.h"
#include "scene.h"

#include <SDL3/SDL.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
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

bool check(HRESULT hr, const char *what) {
    if (SUCCEEDED(hr)) return true;
    std::fprintf(stderr, "D3D12: %s failed: 0x%08lx\n", what, static_cast<unsigned long>(hr));
    return false;
}

D3D12_RESOURCE_BARRIER transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

class D3D12Renderer final : public Renderer {
public:
    explicit D3D12Renderer(Window &window)
        : _window(window) {}
    ~D3D12Renderer() override;

    bool init() override;
    void resize(int width, int height) override;
    void draw(const RenderFrame &frame) override;
    void present() override {}

private:
    bool create_device();
    bool create_swapchain();
    bool create_targets();
    bool create_pipeline();
    bool create_buffers();
    bool create_commands();
    void destroy_targets();
    void wait_gpu();
    bool create_upload_buffer(size_t size, ID3D12Resource **resource, void **mapped);

    Window &_window;
    int _width = 0;
    int _height = 0;

    IDXGIFactory2 *_factory = nullptr;
    ID3D12Device *_device = nullptr;
    ID3D12CommandQueue *_queue = nullptr;
    IDXGISwapChain3 *_swapchain = nullptr;
    UINT _frame = 0;

    ID3D12DescriptorHeap *_rtv_heap = nullptr;
    UINT _rtv_size = 0;
    ID3D12Resource *_render_targets[2]{};
    ID3D12DescriptorHeap *_dsv_heap = nullptr;
    ID3D12Resource *_depth = nullptr;

    ID3D12RootSignature *_root = nullptr;
    ID3D12PipelineState *_pipeline = nullptr;
    ID3D12Resource *_vb = nullptr;
    D3D12_VERTEX_BUFFER_VIEW _vb_view{};
    ID3D12Resource *_ib = nullptr;
    D3D12_INDEX_BUFFER_VIEW _ib_view{};
    ID3D12Resource *_cb = nullptr;
    void *_cb_mapped = nullptr;

    ID3D12CommandAllocator *_allocator = nullptr;
    ID3D12GraphicsCommandList *_list = nullptr;
    ID3D12Fence *_fence = nullptr;
    HANDLE _fence_event = nullptr;
    UINT64 _fence_value = 0;
};

D3D12Renderer::~D3D12Renderer() {
    if (_device != nullptr) wait_gpu();
    if (_fence_event != nullptr) CloseHandle(_fence_event);
    release(_fence);
    release(_list);
    release(_allocator);
    release(_cb);
    release(_ib);
    release(_vb);
    release(_pipeline);
    release(_root);
    destroy_targets();
    release(_dsv_heap);
    release(_rtv_heap);
    release(_swapchain);
    release(_queue);
    release(_device);
    release(_factory);
}

bool D3D12Renderer::create_device() {
    IDXGIFactory1 *factory1 = nullptr;
    if (!check(CreateDXGIFactory1(IID_IDXGIFactory1, reinterpret_cast<void **>(&factory1)), "CreateDXGIFactory1"))
        return false;
    const HRESULT factory_hr = factory1->QueryInterface(IID_IDXGIFactory2, reinterpret_cast<void **>(&_factory));
    release(factory1);
    if (!check(factory_hr, "IDXGIFactory2")) return false;
    IDXGIAdapter1 *adapter = nullptr;
    if (!check(_factory->EnumAdapters1(0, &adapter), "EnumAdapters1")) return false;
    const HRESULT hr =
        D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_ID3D12Device, reinterpret_cast<void **>(&_device));
    release(adapter);
    if (!check(hr, "D3D12CreateDevice")) return false;

    D3D12_COMMAND_QUEUE_DESC queue{};
    queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    return check(_device->CreateCommandQueue(&queue, IID_ID3D12CommandQueue, reinterpret_cast<void **>(&_queue)),
        "CreateCommandQueue");
}

bool D3D12Renderer::create_swapchain() {
    SDL_Window *sdl = static_cast<SDL_Window *>(_window.native_handle());
    SDL_PropertiesID props = SDL_GetWindowProperties(sdl);
    HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (hwnd == nullptr) {
        std::fprintf(stderr, "D3D12: no HWND\n");
        return false;
    }

    _width = _window.width();
    _height = _window.height();

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = static_cast<UINT>(_width);
    desc.Height = static_cast<UINT>(_height);
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    IDXGISwapChain1 *swapchain1 = nullptr;
    if (!check(_factory->CreateSwapChainForHwnd(_queue, hwnd, &desc, nullptr, nullptr, &swapchain1),
            "CreateSwapChainForHwnd"))
        return false;
    const HRESULT hr = swapchain1->QueryInterface(IID_IDXGISwapChain3, reinterpret_cast<void **>(&_swapchain));
    release(swapchain1);
    return check(hr, "IDXGISwapChain3");
}

bool D3D12Renderer::create_targets() {
    D3D12_DESCRIPTOR_HEAP_DESC rtv_heap{};
    rtv_heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtv_heap.NumDescriptors = 2;
    if (!check(
            _device->CreateDescriptorHeap(&rtv_heap, IID_ID3D12DescriptorHeap, reinterpret_cast<void **>(&_rtv_heap)),
            "RTV descriptor heap"))
        return false;
    _rtv_size = _device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_CPU_DESCRIPTOR_HANDLE handle = _rtv_heap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < 2; ++i) {
        if (!check(_swapchain->GetBuffer(i, IID_ID3D12Resource, reinterpret_cast<void **>(&_render_targets[i])),
                "swapchain GetBuffer"))
            return false;
        _device->CreateRenderTargetView(_render_targets[i], nullptr, handle);
        handle.ptr += _rtv_size;
    }

    D3D12_DESCRIPTOR_HEAP_DESC dsv_heap{};
    dsv_heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsv_heap.NumDescriptors = 1;
    if (!check(
            _device->CreateDescriptorHeap(&dsv_heap, IID_ID3D12DescriptorHeap, reinterpret_cast<void **>(&_dsv_heap)),
            "DSV descriptor heap"))
        return false;

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC depth{};
    depth.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depth.Width = static_cast<UINT64>(_width);
    depth.Height = static_cast<UINT>(_height);
    depth.DepthOrArraySize = 1;
    depth.MipLevels = 1;
    depth.Format = DXGI_FORMAT_D32_FLOAT;
    depth.SampleDesc.Count = 1;
    depth.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    depth.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = DXGI_FORMAT_D32_FLOAT;
    clear.DepthStencil.Depth = 1.0f;
    if (!check(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &depth, D3D12_RESOURCE_STATE_DEPTH_WRITE,
                   &clear, IID_ID3D12Resource, reinterpret_cast<void **>(&_depth)),
            "depth resource"))
        return false;
    _device->CreateDepthStencilView(_depth, nullptr, _dsv_heap->GetCPUDescriptorHandleForHeapStart());
    return true;
}

bool D3D12Renderer::create_pipeline() {
    ID3DBlob *vs_code = nullptr;
    ID3DBlob *ps_code = nullptr;
    ID3DBlob *errors = nullptr;
    if (FAILED(D3DCompile(
            kHlsl, std::strlen(kHlsl), "scene.hlsl", nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vs_code, &errors))) {
        std::fprintf(stderr, "D3D12 VS compile failed: %s\n",
            errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        release(errors);
        return false;
    }
    if (FAILED(D3DCompile(
            kHlsl, std::strlen(kHlsl), "scene.hlsl", nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &ps_code, &errors))) {
        std::fprintf(stderr, "D3D12 PS compile failed: %s\n",
            errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        release(errors);
        release(vs_code);
        return false;
    }
    release(errors);

    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    parameter.Descriptor.ShaderRegister = 0;
    D3D12_ROOT_SIGNATURE_DESC signature{};
    signature.NumParameters = 1;
    signature.pParameters = &parameter;
    signature.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ID3DBlob *signature_blob = nullptr;
    if (FAILED(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &signature_blob, &errors))) {
        std::fprintf(stderr, "D3D12: SerializeRootSignature failed: %s\n",
            errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        release(errors);
        release(vs_code);
        release(ps_code);
        return false;
    }
    release(errors);
    const HRESULT hr = _device->CreateRootSignature(0, signature_blob->GetBufferPointer(),
        signature_blob->GetBufferSize(), IID_ID3D12RootSignature, reinterpret_cast<void **>(&_root));
    release(signature_blob);
    if (!check(hr, "CreateRootSignature")) {
        release(vs_code);
        release(ps_code);
        return false;
    }

    D3D12_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,                 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {  "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 3 * sizeof(float), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {   "COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 6 * sizeof(float), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = _root;
    pso.VS = {vs_code->GetBufferPointer(), vs_code->GetBufferSize()};
    pso.PS = {ps_code->GetBufferPointer(), ps_code->GetBufferSize()};
    pso.InputLayout = {elements, 3};
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pso.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pso.SampleDesc.Count = 1;
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.BlendState.RenderTarget[0].BlendEnable = FALSE;
    pso.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
    pso.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
    pso.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    pso.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    pso.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
    pso.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.DepthStencilState.DepthEnable = TRUE;
    pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pso.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    const HRESULT pipeline_hr =
        _device->CreateGraphicsPipelineState(&pso, IID_ID3D12PipelineState, reinterpret_cast<void **>(&_pipeline));
    release(vs_code);
    release(ps_code);
    return check(pipeline_hr, "CreateGraphicsPipelineState");
}

bool D3D12Renderer::create_upload_buffer(size_t size, ID3D12Resource **resource, void **mapped) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (!check(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                   nullptr, IID_ID3D12Resource, reinterpret_cast<void **>(resource)),
            "upload resource"))
        return false;
    return check((*resource)->Map(0, nullptr, mapped), "upload Map");
}

bool D3D12Renderer::create_buffers() {
    const Mesh &mesh = scene_mesh();
    void *mapped = nullptr;
    const size_t vertex_bytes = mesh.vertices.size() * sizeof(Vertex);
    if (!create_upload_buffer(vertex_bytes, &_vb, &mapped)) return false;
    std::memcpy(mapped, mesh.vertices.data(), vertex_bytes);
    _vb->Unmap(0, nullptr);
    _vb_view.BufferLocation = _vb->GetGPUVirtualAddress();
    _vb_view.SizeInBytes = static_cast<UINT>(vertex_bytes);
    _vb_view.StrideInBytes = sizeof(Vertex);

    mapped = nullptr;
    const size_t index_bytes = mesh.indices.size() * sizeof(uint16_t);
    if (!create_upload_buffer(index_bytes, &_ib, &mapped)) return false;
    std::memcpy(mapped, mesh.indices.data(), index_bytes);
    _ib->Unmap(0, nullptr);
    _ib_view.BufferLocation = _ib->GetGPUVirtualAddress();
    _ib_view.SizeInBytes = static_cast<UINT>(index_bytes);
    _ib_view.Format = DXGI_FORMAT_R16_UINT;

    return create_upload_buffer(256, &_cb, &_cb_mapped);
}

bool D3D12Renderer::create_commands() {
    if (!check(_device->CreateCommandAllocator(
                   D3D12_COMMAND_LIST_TYPE_DIRECT, IID_ID3D12CommandAllocator, reinterpret_cast<void **>(&_allocator)),
            "CreateCommandAllocator"))
        return false;
    if (!check(_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, _allocator, nullptr,
                   IID_ID3D12GraphicsCommandList, reinterpret_cast<void **>(&_list)),
            "CreateCommandList"))
        return false;
    _list->Close();
    if (!check(_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, reinterpret_cast<void **>(&_fence)),
            "CreateFence"))
        return false;
    _fence_event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (_fence_event == nullptr) std::fprintf(stderr, "D3D12: CreateEvent failed\n");
    return _fence_event != nullptr;
}

void D3D12Renderer::destroy_targets() {
    for (auto &target : _render_targets)
        release(target);
    release(_depth);
    release(_dsv_heap);
    release(_rtv_heap);
}

void D3D12Renderer::wait_gpu() {
    if (_fence == nullptr || _fence->GetCompletedValue() >= _fence_value) return;
    _fence->SetEventOnCompletion(_fence_value, _fence_event);
    WaitForSingleObject(_fence_event, INFINITE);
}

bool D3D12Renderer::init() {
    return create_device()
        && create_swapchain()
        && create_targets()
        && create_pipeline()
        && create_buffers()
        && create_commands();
}

void D3D12Renderer::resize(int width, int height) {
    if (_swapchain == nullptr || width <= 0 || height <= 0) return;
    wait_gpu();
    _width = width;
    _height = height;
    destroy_targets();
    _swapchain->ResizeBuffers(2, static_cast<UINT>(_width), static_cast<UINT>(_height), DXGI_FORMAT_R8G8B8A8_UNORM, 0);
    create_targets();
}

void D3D12Renderer::draw(const RenderFrame &frame) {
    wait_gpu();
    _allocator->Reset();
    _list->Reset(_allocator, _pipeline);
    _frame = _swapchain->GetCurrentBackBufferIndex();
    ID3D12Resource *target = _render_targets[_frame];

    auto barrier = transition(target, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    _list->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = _rtv_heap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(_frame) * _rtv_size;
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = _dsv_heap->GetCPUDescriptorHandleForHeapStart();
    _list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    const float clear[4] = {frame.clear.x, frame.clear.y, frame.clear.z, 1.0f};
    _list->ClearRenderTargetView(rtv, clear, 0, nullptr);
    _list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    D3D12_VIEWPORT viewport{0, 0, static_cast<float>(_width), static_cast<float>(_height), 0, 1};
    D3D12_RECT scissor{0, 0, _width, _height};
    _list->RSSetViewports(1, &viewport);
    _list->RSSetScissorRects(1, &scissor);
    _list->SetGraphicsRootSignature(_root);
    _list->SetGraphicsRootConstantBufferView(0, _cb->GetGPUVirtualAddress());
    _list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    _list->IASetVertexBuffers(0, 1, &_vb_view);
    _list->IASetIndexBuffer(&_ib_view);
    std::memcpy(_cb_mapped, &frame.uniforms, sizeof(Uniforms));
    _list->DrawIndexedInstanced(static_cast<UINT>(scene_mesh().indices.size()), 1, 0, 0, 0);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    _list->ResourceBarrier(1, &barrier);
    _list->Close();

    ID3D12CommandList *lists[] = {_list};
    _queue->ExecuteCommandLists(1, lists);
    _swapchain->Present(1, 0);
    _queue->Signal(_fence, ++_fence_value);
}

}   // namespace

std::unique_ptr<Renderer> create_d3d12_renderer(Window &window) { return std::make_unique<D3D12Renderer>(window); }

std::unique_ptr<Renderer> create_renderer(Api api, Window &window) {
    if (api != Api::D3D12) return nullptr;
    return create_d3d12_renderer(window);
}

}   // namespace demo
