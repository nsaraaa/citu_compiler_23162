#pragma once
#include <memory>
#include <ostream>
#include <string>
#include <vector>
#include "common/Diagnostics.h"
#include "common/Token.h"
#include "parser/Grammar.h"

namespace citu {

struct ParseNode {
    std::string symbol;
    std::string lexeme;      // terminals only
    int line = 0;
    int col = 0;
    int production = 0;      // non-terminals only
    bool terminal = false;
    std::vector<std::unique_ptr<ParseNode>> children;
};

class Parser {
public:
    Parser(const Grammar& grammar, DiagnosticList& diag) : g_(grammar), diag_(diag) {}

    std::unique_ptr<ParseNode> parse(const std::vector<Token>& tokens, std::ostream* trace);

    static void dumpTree(std::ostream& os, const ParseNode& node, int depth = 0);

private:
    const Grammar& g_;
    DiagnosticList& diag_;
    int productionsApplied_ = 0;

    void syntaxError(const Token& tok, const std::string& detail);
    bool validateProgram(const ParseNode& root, const Token& eof);

public:
    int productionsApplied() const { return productionsApplied_; }
};

} // namespace citu