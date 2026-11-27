#include "lexer/Lexer.h"
#include <cctype>
#include <cstdint>
#include <stdexcept>
#include <unordered_map>

namespace citu {
namespace {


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

std::string decode(const std::string& body) {
    std::string r;
    for (size_t i = 0; i < body.size(); ++i) {
        if (body[i] != '\\') { r += body[i]; continue; }
        char n = body[++i];
        r += (n == 'n') ? '\n' : (n == 't') ? '\t' : (n == 'r') ? '\r' : (n == '0') ? '\0' : n;
    }
    return r;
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
    tok.offset = start;
    tok.length = pos_ - start;
    try {
        switch (t) {
            case TokenType::INT_LITERAL: {
                long long v = std::stoll(tok.lexeme);
                if (v > INT32_MAX) throw std::out_of_range("int");
                tok.value = std::to_string(v);
                break;
            }
            case TokenType::FLOAT_LITERAL:
                (void)std::stod(tok.lexeme);   // throws if out of range
                tok.value = tok.lexeme;
                break;
            case TokenType::CHAR_LITERAL:
            case TokenType::STRING_LITERAL:
                tok.value = decode(tok.lexeme.substr(1, tok.lexeme.size() - 2));
                break;
            default:
                break;
        }
    } catch (const std::out_of_range&) {
        error(l, c, "numeric literal '" + tok.lexeme + "' is out of range");
        return;
    }
    out.push_back(std::move(tok));
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> out;
    while (true) {
        skipTrivia();
        if (eof()) break;
        char ch = peek();
        if (isIdStart(ch))      
            scanWord(out);
        else if (isDigit(ch))   
            scanNumber(out);
        else if (ch == '"')     
            scanString(out);
        else if (ch == '\'')    
            scanChar(out);
        else                    
            scanSymbol(out);
    }
    Token e;
    e.type = TokenType::END_OF_FILE;
    e.line = line_;
    e.col = col_;
    e.offset = src_.size();
    e.length = 0;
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
    emit(out, isKeyword(w) ? TokenType::KEYWORD : TokenType::IDENTIFIER, start, l, c);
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
            while (peek() == '&') advance();
            error(l, c, "unexpected '&': use 'aur' for logical AND");
            return;
        case '|':
            advance();
            while (peek() == '|') advance();
            error(l, c, "unexpected '|': use 'ya' for logical OR");
            return;
        default: {
            unsigned char u = static_cast<unsigned char>(ch);
            advance();
            if (u >= 0x80) {   // collapse a UTF-8 sequence into one error
                while (!eof() && (static_cast<unsigned char>(peek()) & 0xC0) == 0x80) advance();
                error(l, c, "unrecognized non-ASCII character");
                return;
            }
            std::string shown(1, ch);
            if (!std::isprint(u)) {
                static const char* hex = "0123456789ABCDEF";
                shown = std::string("\\x") + hex[u >> 4] + hex[u & 15];
            }
            error(l, c, "unrecognized character '" + shown + "'");
        }
    }
}

} // namespace citu