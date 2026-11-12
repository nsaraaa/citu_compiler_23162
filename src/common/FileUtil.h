#pragma once
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace citu {

inline bool readFile(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

inline void makeParentDirs(const std::string& path) {
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
}

inline std::string fileStem(const std::string& path) {
    return std::filesystem::path(path).stem().string();
}

} // namespace citu