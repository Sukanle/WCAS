#include <stdint.h>

#include <algorithm>

#include "SKL/WCAS/Private/Geometry/ProcessTree.h"

namespace WCAS_IMPL geometry {

auto collect_descendant(int32_t pid) -> std::vector<int32_t> {
    std::vector<int32_t> result{pid};
    std::vector<int32_t> queue{pid};
    for (size_t index = 0; index < queue.size(); ++index) {
        const auto parent = queue[index];
        if (auto children = read_pid_children(parent)) {
            for (const auto child : *children) {
                if (std::ranges::find(result, child) == result.end()) {
                    result.push_back(child);
                    queue.push_back(child);
                }
            }
        }
    }
    return result;
}

}   // namespace WCAS_IMPL geometry