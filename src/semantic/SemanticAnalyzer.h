#pragma once

#include <iosfwd>
#include <string>
#include "parser/Parser.h"

namespace citu {

class SemanticAnalyzer {
public:
    static void writeSymbols(const ParseNode& root, const std::string& sourceName,
                             std::ostream& out);
};

} // namespace citu