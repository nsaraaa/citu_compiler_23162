#pragma once

#include <iosfwd>
#include <string>
#include "common/Diagnostics.h"
#include "parser/Parser.h"

namespace citu {

class SemanticAnalyzer {
public:
    static bool writeSymbols(const ParseNode& root, const std::string& sourceName,
                             std::ostream& out, DiagnosticList& diagnostics);
};

} // namespace citu