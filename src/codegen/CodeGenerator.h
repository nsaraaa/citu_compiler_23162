#pragma once

#include <iosfwd>
#include <string>

#include "common/Diagnostics.h"
#include "parser/Parser.h"

namespace citu {

class CodeGenerator {
public:
    static bool writeAssembly(const ParseNode& root, const std::string& sourceName,
                              std::ostream& out, DiagnosticList& diagnostics);
};

} // namespace citu
