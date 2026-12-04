#include <stdint.h>

#include <fstream>
#include <string>
#include <vector>

#include <boost/algorithm/string.hpp>
#include <boost/filesystem.hpp>
#include <boost/lexical_cast.hpp>
#include <fmt/format.h>

#include "SKL/WCAS/Private/Geometry/ProcessTree.h"

namespace WCAS_IMPL geometry::linux {

auto read_pid_children(int32_t pid) -> optional<std::vector<int32_t>> {
    namespace fs = boost::filesystem;
    std::vector<int32_t> children;

    // -------------------- 快速路径 --------------------
    const auto children_path = fmt::format("/proc/{0}/task/{0}/children", pid);
    std::ifstream children_file(children_path);
    std::string data;
    if (children_file.is_open() && std::getline(children_file, data)) {
        std::vector<std::string> parts;
        boost::algorithm::split(parts, data, boost::algorithm::is_space(), boost::algorithm::token_compress_on);
        for (const auto &part : parts) {
            if (part.empty()) continue;
            try {
                children.push_back(boost::lexical_cast<int32_t>(part));
            } catch (const boost::bad_lexical_cast &) {}
        }
        if (!children.empty()) return children;
    }

    // -------------------- 回退路径 --------------------
    fs::path proc_dir("/proc");
    if (!fs::exists(proc_dir) || !fs::is_directory(proc_dir)) return std::nullopt;

    children.clear();
    for (fs::directory_iterator it(proc_dir); it != fs::directory_iterator(); ++it) {
        if (!fs::is_directory(it->status())) continue;
        std::string name = it->path().filename().string();
        int32_t candidate_pid;
        try {
            candidate_pid = boost::lexical_cast<int32_t>(name);
        } catch (const boost::bad_lexical_cast &) {
            continue;
        }
        std::ifstream stat_file("/proc/" + name + "/stat");
        if (!stat_file.is_open()) continue;
        std::string stat_data;
        if (!std::getline(stat_file, stat_data)) continue;
        size_t close_paren = stat_data.rfind(')');
        if (close_paren == std::string::npos) continue;
        std::string after_comm = stat_data.substr(close_paren + 1);
        std::vector<std::string> fields;
        boost::algorithm::split(fields, after_comm, boost::algorithm::is_space(), boost::algorithm::token_compress_on);
        if (fields.size() >= 2) {
            int32_t ppid;
            try {
                ppid = boost::lexical_cast<int32_t>(fields[1]);
            } catch (const boost::bad_lexical_cast &) {
                continue;
            }
            if (ppid == pid) children.push_back(candidate_pid);
        }
    }
    return children;
}

}   // namespace geometry::linux

namespace WCAS_IMPL geometry {

// Platform hook: the common BFS in Geometry/ProcessTree.cpp calls this.
auto read_pid_children(int32_t pid) -> optional<std::vector<int32_t>> { return linux::read_pid_children(pid); }

}   // namespace WCAS_IMPL geometry
