#pragma once
#include <string>
#include <vector>
#include "common/Token.h"
#include "common/Diagnostics.h"

namespace citu {

class Lexer {
public:
    Lexer(std::string source, DiagnosticList& diag);
    std::vector<Token> tokenize();

private:
    std::string src_;
    DiagnosticList& diag_;
    size_t pos_ = 0;
    int line_ = 1;
    int col_ = 1;

    bool eof() const { return pos_ >= src_.size(); }
    char peek(size_t off = 0) const {
        return (pos_ + off < src_.size()) ? src_[pos_ + off] : '\0';
    }
    char advance();
    void error(int l, int c, const std::string& m) { diag_.error("lexer", l, c, m); }
    void emit(std::vector<Token>& out, TokenType t, size_t start, int l, int c);

    void skipTrivia();
    void scanWord(std::vector<Token>& out);
    void scanNumber(std::vector<Token>& out);
    void scanString(std::vector<Token>& out);
    void scanChar(std::vector<Token>& out);
    void scanSymbol(std::vector<Token>& out);
};

} // namespace citu