#pragma once

#include <memory>
#include <string>
#include "parser/Parser.h"

namespace citu {

bool readParseTree(const std::string& path, std::unique_ptr<ParseNode>& root,
                   std::string& sourceName, std::string& error);

} // namespace citu