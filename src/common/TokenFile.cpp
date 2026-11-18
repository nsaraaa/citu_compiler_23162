#include "common/TokenFile.h"
#include "common/FileUtil.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>

namespace citu {
namespace {

const char* kMagic = "#CITU-TOKENS 2";

bool hasValue(TokenType t) {
    return t == TokenType::INT_LITERAL || t == TokenType::FLOAT_LITERAL ||
           t == TokenType::CHAR_LITERAL || t == TokenType::STRING_LITERAL;
}

std::string esc(const std::string& s) {
    std::string r;
    for (char c : s) {
        switch (c) {
            case '\\': r += "\\\\"; break;
            case '\n': r += "\\n";  break;
            case '\t': r += "\\t";  break;
            case '\r': r += "\\r";  break;
            case '\0': r += "\\0";  break;
            default:   r += c;
        }
    }
    return r;
}

bool unesc(const std::string& s, std::string& r) {
    r.clear();
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\') { r += s[i]; continue; }
        if (++i >= s.size()) return false;
        switch (s[i]) {
            case 'n': r += '\n'; break;
            case 't': r += '\t'; break;
            case 'r': r += '\r'; break;
            case '0': r += '\0'; break;
            case '\\': r += '\\'; break;
            default: return false;
        }
    }
    return true;
}

bool toInt(const std::string& s, long long& v) {
    if (s.empty()) return false;
    auto res = std::from_chars(s.data(), s.data() + s.size(), v);
    return res.ec == std::errc() && res.ptr == s.data() + s.size();
}

std::vector<std::string> split(const std::string& l) {
    std::vector<std::string> f;
    size_t a = 0;
    while (true) {
        size_t b = l.find('\t', a);
        if (b == std::string::npos) { f.push_back(l.substr(a)); break; }
        f.push_back(l.substr(a, b - a));
        a = b + 1;
    }
    return f;
}

bool allDigits(const std::string& x) {
    return !x.empty() && std::all_of(x.begin(), x.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool lexemeOk(const Token& t) {
    const std::string& s = t.lexeme;
    switch (t.type) {
        case TokenType::KEYWORD:    return isKeyword(s);
        case TokenType::OPERATOR:   return isOperator(s);
        case TokenType::PUNCTUATOR: return isPunctuator(s);
        case TokenType::END_OF_FILE:return s.empty();
        case TokenType::INT_LITERAL:return allDigits(s);
        case TokenType::FLOAT_LITERAL: {
            size_t d = s.find('.');
            return d != std::string::npos && allDigits(s.substr(0, d)) && allDigits(s.substr(d + 1));
        }
        case TokenType::CHAR_LITERAL:
            return s.size() >= 3 && s.front() == '\'' && s.back() == '\'' && t.value.size() == 1;
        case TokenType::STRING_LITERAL:
            return s.size() >= 2 && s.front() == '"' && s.back() == '"';
        case TokenType::IDENTIFIER:
            return !s.empty() && (std::isalpha((unsigned char)s[0]) || s[0] == '_') &&
                   std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum((unsigned char)c) || c == '_'; }) &&
                   !isKeyword(s);
    }
    return false;
}

} // namespace

bool TokenFile::write(const std::string& path, const std::vector<Token>& tokens,
                      const std::string& sourceName) {
    makeParentDirs(path);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f << kMagic << "\n#source\t" << esc(sourceName)
      << "\n#count\t" << tokens.size()
      << "\n#cols\tline\tcol\toffset\tlength\ttype\tlexeme\tvalue\n";
    for (const auto& t : tokens)
        f << t.line << '\t' << t.col << '\t' << t.offset << '\t' << t.length << '\t'
          << tokenTypeName(t.type) << '\t' << esc(t.lexeme) << '\t'
          << (hasValue(t.type) ? esc(t.value) : "-") << '\n';
    f.flush();
    return f.good();
}

bool TokenFile::read(const std::string& path, std::vector<Token>& tokens,
                     std::string& sourceName, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot open token file '" + path + "'"; return false; }
    tokens.clear();

    std::string line;
    int ln = 0;
    auto fail = [&](const std::string& m) {
        error = path + ":" + std::to_string(ln) + ": " + m;
        return false;
    };
    auto next = [&]() {
        ++ln;
        if (!std::getline(in, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    };

    if (!next() || line != kMagic)
        return fail(std::string("not a CITU token file (expected header '") + kMagic + "')");
    if (!next() || line.rfind("#source\t", 0) != 0 || !unesc(line.substr(8), sourceName))
        return fail("missing or invalid #source line");
    long long count = 0;
    if (!next() || line.rfind("#count\t", 0) != 0 || !toInt(line.substr(7), count) || count < 1)
        return fail("missing or invalid #count line");
    if (!next() || line.rfind("#cols\t", 0) != 0) return fail("missing #cols line");

    size_t prevEnd = 0;
    long long pl = 1, pc = 1;
    while (next()) {
        if (!tokens.empty() && tokens.back().type == TokenType::END_OF_FILE)
            return fail("tokens found after EOF");
        auto f = split(line);
        if (f.size() != 7) return fail("expected 7 fields, found " + std::to_string(f.size()));

        long long L, C, O, N;
        if (!toInt(f[0], L) || !toInt(f[1], C) || !toInt(f[2], O) || !toInt(f[3], N) ||
            L < 1 || C < 1 || O < 0 || N < 0)
            return fail("invalid numeric field");

        Token t;
        if (!tokenTypeFromName(f[4], t.type)) return fail("unknown token type '" + f[4] + "'");
        if (!unesc(f[5], t.lexeme)) return fail("invalid escape in lexeme");
        if (hasValue(t.type)) {
            if (!unesc(f[6], t.value)) return fail("invalid escape in value");
        } else if (f[6] != "-") {
            return fail("value must be '-' for " + f[4]);
        }
        if (!lexemeOk(t)) return fail("lexeme '" + t.lexeme + "' is not a valid " + f[4]);
        if (static_cast<size_t>(O) < prevEnd) return fail("token overlaps previous token");
        if (L < pl || (L == pl && C < pc)) return fail("token position goes backwards");

        t.line = static_cast<int>(L); t.col = static_cast<int>(C);
        t.offset = static_cast<size_t>(O); t.length = static_cast<size_t>(N);
        prevEnd = t.offset + t.length; pl = L; pc = C;
        tokens.push_back(std::move(t));
    }
    if (tokens.empty() || tokens.back().type != TokenType::END_OF_FILE)
        return fail("missing EOF token (truncated file?)");
    if (static_cast<long long>(tokens.size()) != count)
        return fail("header declares " + std::to_string(count) + " tokens, file has " +
                    std::to_string(tokens.size()));
    return true;
}

} // namespace citu