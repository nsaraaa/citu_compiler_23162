#include "common/TokenFile.h"
#include "common/FileUtil.h"
#include <fstream>

namespace citu {
namespace {

std::string esc(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (c == '\\') r += "\\\\";
        else if (c == '\n') r += "\\n";
        else if (c == '\t') r += "\\t";
        else if (c == '\r') r += "\\r";
        else r += c;
    }
    return r;
}

std::string unesc(const std::string& s) {
    std::string r;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            r += (n == 'n') ? '\n' : (n == 't') ? '\t' : (n == 'r') ? '\r' : n;
        } else {
            r += s[i];
        }
    }
    return r;
}

} // namespace

bool TokenFile::write(const std::string& path, const std::vector<Token>& tokens,
                      const std::string& sourceName) {
    makeParentDirs(path);
    std::ofstream f(path);
    if (!f) return false;
    f << "# CITU token stream v1\n";
    f << "# source: " << sourceName << "\n";
    f << "# line\tcol\ttype\tlexeme\n";
    for (const auto& t : tokens)
        f << t.line << '\t' << t.col << '\t' << tokenTypeName(t.type) << '\t'
          << esc(t.lexeme) << '\n';
    return true;
}

bool TokenFile::read(const std::string& path, std::vector<Token>& tokens,
                     std::string& sourceName, std::string& error) {
    std::ifstream f(path);
    if (!f) { error = "cannot open token file '" + path + "'"; return false; }
    tokens.clear();
    sourceName = path;
    std::string line;
    int lineNo = 0;
    while (std::getline(f, line)) {
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line[0] == '#') {
            const std::string tag = "# source: ";
            if (line.compare(0, tag.size(), tag) == 0) sourceName = line.substr(tag.size());
            continue;
        }
        size_t a = line.find('\t');
        size_t b = (a == std::string::npos) ? a : line.find('\t', a + 1);
        size_t c = (b == std::string::npos) ? b : line.find('\t', b + 1);
        if (c == std::string::npos) {
            error = "malformed token at " + path + ":" + std::to_string(lineNo);
            return false;
        }
        Token t;
        try {
            t.line = std::stoi(line.substr(0, a));
            t.col  = std::stoi(line.substr(a + 1, b - a - 1));
        } catch (...) {
            error = "bad line/column at " + path + ":" + std::to_string(lineNo);
            return false;
        }
        if (!tokenTypeFromName(line.substr(b + 1, c - b - 1), t.type)) {
            error = "unknown token type at " + path + ":" + std::to_string(lineNo);
            return false;
        }
        t.lexeme = unesc(line.substr(c + 1));
        tokens.push_back(t);
    }
    if (tokens.empty() || tokens.back().type != TokenType::END_OF_FILE) {
        Token e;
        e.type = TokenType::END_OF_FILE;
        e.line = tokens.empty() ? 1 : tokens.back().line;
        tokens.push_back(e);
    }
    return true;
}

} // namespace citu