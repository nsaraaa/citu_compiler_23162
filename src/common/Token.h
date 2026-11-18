#pragma once
#include <cstddef>
#include <string>
#include <unordered_set>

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

inline bool isKeyword(const std::string& s) {
    static const std::unordered_set<std::string> k = {
        "shuru","khatam","kaam","agar","warna","jabtak","liye",
        "nikalo","jari","wapas","likho","padho",
        "aur","ya","nahi","sach","jhoot",
        "int","float","char","bool","void","struct"};
    return k.count(s) > 0;
}
inline bool isOperator(const std::string& s) {
    static const std::unordered_set<std::string> k = {
        "+","-","*","/","%","=","<",">","==","!=","<=",">="};
    return k.count(s) > 0;
}
inline bool isPunctuator(const std::string& s) {
    static const std::unordered_set<std::string> k = {
        "(",")","{","}","[","]",",",";",":","."};
    return k.count(s) > 0;
}

struct Token {
    TokenType type = TokenType::END_OF_FILE;
    std::string lexeme;
    std::string value;        
    int line = 0;
    int col = 0;
    size_t offset = 0;       
    size_t length = 0;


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