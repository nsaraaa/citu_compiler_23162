#include "lexer/Lexer.h"
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace citu {
namespace {

const std::unordered_set<std::string> kKeywords = {
    "shuru", "khatam", "kaam", "agar", "warna", "jabtak", "liye",
    "nikalo", "jari", "wapas", "likho", "padho",
    "aur", "ya", "nahi", "sach", "jhoot",
    "int", "float", "char", "bool", "void", "struct"
};

// Constructs that are deliberately NOT part of CITU.
const std::unordered_map<std::string, std::string> kUnsupported = {
    {"karo",  "do-while loops ('karo') are not supported in CITU"},
    {"class", "classes are not supported in CITU; use 'struct' instead"}
};

bool isIdStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool isIdChar(char c)  { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
bool isDigit(char c)   { return c >= '0' && c <= '9'; }
bool isEscape(char c) {
    return c == 'n' || c == 't' || c == 'r' || c == '0' || c == '\\' || c == '"' || c == '\'';
}

} // namespace

Lexer::Lexer(std::string source, DiagnosticList& diag)
    : src_(std::move(source)), diag_(diag) {}

char Lexer::advance() {
    char ch = src_[pos_++];
    if (ch == '\n') { ++line_; col_ = 1; } else { ++col_; }
    return ch;
}

void Lexer::emit(std::vector<Token>& out, TokenType t, size_t start, int l, int c) {
    Token tok;
    tok.type = t;
    tok.lexeme = src_.substr(start, pos_ - start);
    tok.line = l;
    tok.col = c;
    out.push_back(tok);
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> out;
    while (true) {
        skipTrivia();
        if (eof()) break;
        char ch = peek();
        if (isIdStart(ch))      scanWord(out);
        else if (isDigit(ch))   scanNumber(out);
        else if (ch == '"')     scanString(out);
        else if (ch == '\'')    scanChar(out);
        else                    scanSymbol(out);
    }
    Token e;
    e.type = TokenType::END_OF_FILE;
    e.line = line_;
    e.col = col_;
    out.push_back(e);
    return out;
}

void Lexer::skipTrivia() {
    while (!eof()) {
        char ch = peek();
        if (std::isspace(static_cast<unsigned char>(ch))) {
            advance();
        } else if (ch == '/' && peek(1) == '/') {
            while (!eof() && peek() != '\n') advance();
        } else if (ch == '/' && peek(1) == '*') {
            int l = line_, c = col_;
            advance(); advance();
            bool closed = false;
            while (!eof()) {
                if (peek() == '*' && peek(1) == '/') { advance(); advance(); closed = true; break; }
                advance();
            }
            if (!closed) error(l, c, "unterminated block comment");
        } else {
            break;
        }
    }
}

void Lexer::scanWord(std::vector<Token>& out) {
    size_t start = pos_;
    int l = line_, c = col_;
    while (!eof() && isIdChar(peek())) advance();
    std::string w = src_.substr(start, pos_ - start);
    auto bad = kUnsupported.find(w);
    if (bad != kUnsupported.end()) { error(l, c, bad->second); return; }
    emit(out, kKeywords.count(w) ? TokenType::KEYWORD : TokenType::IDENTIFIER, start, l, c);
}

void Lexer::scanNumber(std::vector<Token>& out) {
    size_t start = pos_;
    int l = line_, c = col_;
    bool isFloat = false;
    while (!eof() && isDigit(peek())) advance();
    if (peek() == '.' && isDigit(peek(1))) {
        isFloat = true;
        advance();
        while (!eof() && isDigit(peek())) advance();
    }
    if (isIdStart(peek())) {   // e.g. 1student
        while (!eof() && isIdChar(peek())) advance();
        error(l, c, "invalid token '" + src_.substr(start, pos_ - start) +
                    "': identifiers cannot start with a digit");
        return;
    }
    emit(out, isFloat ? TokenType::FLOAT_LITERAL : TokenType::INT_LITERAL, start, l, c);
}

void Lexer::scanString(std::vector<Token>& out) {
    size_t start = pos_;
    int l = line_, c = col_;
    advance();  // opening quote
    bool ok = true;
    while (true) {
        if (eof() || peek() == '\n') { error(l, c, "unterminated string literal"); return; }
        char ch = advance();
        if (ch == '"') break;
        if (ch == '\\' && !eof() && peek() != '\n') {
            if (!isEscape(peek())) {
                error(line_, col_ - 1, std::string("invalid escape sequence '\\") + peek() + "'");
                ok = false;
            }
            advance();
        }
    }
    if (ok) emit(out, TokenType::STRING_LITERAL, start, l, c);
}

void Lexer::scanChar(std::vector<Token>& out) {
    size_t start = pos_;
    int l = line_, c = col_;
    advance();  // opening quote
    if (eof() || peek() == '\n') { error(l, c, "unterminated character literal"); return; }
    if (peek() == '\'') { advance(); error(l, c, "empty character literal"); return; }
    bool ok = true;
    char ch = advance();
    if (ch == '\\') {
        if (eof() || peek() == '\n') { error(l, c, "unterminated character literal"); return; }
        if (!isEscape(peek())) {
            error(line_, col_ - 1, std::string("invalid escape sequence '\\") + peek() + "'");
            ok = false;
        }
        advance();
    }
    if (peek() == '\'') {
        advance();
        if (ok) emit(out, TokenType::CHAR_LITERAL, start, l, c);
        return;
    }
    while (!eof() && peek() != '\n' && peek() != '\'') advance();
    if (peek() == '\'') {
        advance();
        error(l, c, "character literal must contain exactly one character");
    } else {
        error(l, c, "unterminated character literal");
    }
}

void Lexer::scanSymbol(std::vector<Token>& out) {
    size_t start = pos_;
    int l = line_, c = col_;
    char ch = peek();
    char nx = peek(1);

    if ((ch == '=' || ch == '!' || ch == '<' || ch == '>') && nx == '=') {
        advance(); advance();
        emit(out, TokenType::OPERATOR, start, l, c);
        return;
    }
    switch (ch) {
        case '+': case '-': case '*': case '/': case '%':
        case '=': case '<': case '>':
            advance();
            emit(out, TokenType::OPERATOR, start, l, c);
            return;
        case '(': case ')': case '{': case '}': case '[': case ']':
        case ',': case ';': case ':': case '.':
            advance();
            emit(out, TokenType::PUNCTUATOR, start, l, c);
            return;
        case '!':
            advance();
            error(l, c, "unexpected '!': use 'nahi' for logical NOT or '!=' for inequality");
            return;
        case '&':
            advance();
            error(l, c, "unexpected '&': use 'aur' for logical AND");
            return;
        case '|':
            advance();
            error(l, c, "unexpected '|': use 'ya' for logical OR");
            return;
        default: {
            advance();
            std::string shown(1, ch);
            if (static_cast<unsigned char>(ch) >= 0x80 || !std::isprint(static_cast<unsigned char>(ch))) {
                static const char* hex = "0123456789ABCDEF";
                unsigned char u = static_cast<unsigned char>(ch);
                shown = std::string("\\x") + hex[u >> 4] + hex[u & 15];
            }
            error(l, c, "unrecognized character '" + shown + "'");
        }
    }
}

} // namespace citu