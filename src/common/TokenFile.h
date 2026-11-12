#pragma once
#include <string>
#include <vector>
#include "common/Token.h"

namespace citu {


class TokenFile {
public:
    static bool write(const std::string& path, const std::vector<Token>& tokens,
                      const std::string& sourceName);
    static bool read(const std::string& path, std::vector<Token>& tokens,
                     std::string& sourceName, std::string& error);
};

} // namespace citu