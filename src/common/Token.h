#pragma once
#include <string>

namespace citu {

enum class TokenType {
    KEYWORD, IDENTIFIER, INT_LITERAL, FLOAT_LITERAL, CHAR_LITERAL,
    STRING_LITERAL, OPERATOR, PUNCTUATOR, END_OF_FILE
};

inline const char* tokenTypeName(TokenType t) {
    switch (t) {
        case TokenType::KEYWORD:        return "KEYWORD";
        case TokenType::IDENTIFIER:     return "IDENTIFIER";
        case TokenType::INT_LITERAL:    return "INT_LITERAL";
        case TokenType::FLOAT_LITERAL:  return "FLOAT_LITERAL";
        case TokenType::CHAR_LITERAL:   return "CHAR_LITERAL";
        case TokenType::STRING_LITERAL: return "STRING_LITERAL";
        case TokenType::OPERATOR:       return "OPERATOR";
        case TokenType::PUNCTUATOR:     return "PUNCTUATOR";
        case TokenType::END_OF_FILE:    return "EOF";
    }
    return "UNKNOWN";
}

inline bool tokenTypeFromName(const std::string& s, TokenType& out) {
    for (int i = 0; i <= static_cast<int>(TokenType::END_OF_FILE); ++i) {
        TokenType t = static_cast<TokenType>(i);
        if (s == tokenTypeName(t)) { out = t; return true; }
    }
    return false;
}

struct Token {
    TokenType type = TokenType::END_OF_FILE;
    std::string lexeme;
    int line = 0;
    int col = 0;

    // Name of this token as a grammar terminal.
    std::string terminal() const {
        switch (type) {
            case TokenType::IDENTIFIER:     return "id";
            case TokenType::INT_LITERAL:    return "intlit";
            case TokenType::FLOAT_LITERAL:  return "floatlit";
            case TokenType::CHAR_LITERAL:   return "charlit";
            case TokenType::STRING_LITERAL: return "strlit";
            case TokenType::END_OF_FILE:    return "$";
            default:                        return lexeme;
        }
    }
};

} // namespace citu