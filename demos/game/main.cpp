#include "app.h"
#include "common.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

namespace demo {

const char *api_name(Api api) {
    switch (api) {
        case Api::GL:    return "opengl";
        case Api::VK:    return "vulkan";
        case Api::D3D11: return "d3d11";
        case Api::D3D12: return "d3d12";
    }
    return "unknown";
}


}   // namespace demo

int main(int argc, char **argv) {
    using namespace demo;

    Api api = Api::GL;
    int windows = 2;
    int frames = 0;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--api") == 0 && i + 1 < argc) {
            const std::string value = argv[++i];
            if (value == "gl" || value == "opengl")
                api = Api::GL;
            else if (value == "vk" || value == "vulkan")
                api = Api::VK;
            else if (value == "d3d11")
                api = Api::D3D11;
            else if (value == "d3d12")
                api = Api::D3D12;
            else {
                std::fprintf(stderr, "unknown api '%s' (use gl, vk, d3d11 or d3d12)\n", value.c_str());
                return 2;
            }
        } else if (std::strcmp(argv[i], "--windows") == 0 && i + 1 < argc) {
            windows = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::printf("usage: %s [--api gl|vk|d3d11|d3d12] [--windows N] [--frames N]\n", argv[0]);
            return 0;
        }
    }

#ifndef _WIN32
    if (api == Api::D3D11 || api == Api::D3D12) {
        std::fprintf(stderr, "%s is only available in the Windows build\n", api_name(api));
        return 2;
    }
#endif

    return run_demo(api, windows, frames);
}
