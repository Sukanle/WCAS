#pragma once

#include <stdint.h>

#include <vector>

#include "SKL/WCAS/Types.h"

#include "SKL/WCAS/Private/Config.h"

namespace WCAS_IMPL geometry {

// Platform-neutral process-tree contract. `collect_descendant` is generic BFS;
// only `read_pid_children` is supplied by the platform (Linux reads /proc).
auto read_pid_children(int32_t pid) -> optional<std::vector<int32_t>>;
auto collect_descendant(int32_t pid) -> std::vector<int32_t>;

}   // namespace WCAS_IMPL geometry