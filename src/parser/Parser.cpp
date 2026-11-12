#include "parser/Parser.h"
#include <algorithm>

namespace citu {
namespace {

std::string display(const std::string& term) {
    if (term == "id")       return "identifier";
    if (term == "intlit")   return "integer literal";
    if (term == "floatlit") return "float literal";
    if (term == "charlit")  return "character literal";
    if (term == "strlit")   return "string literal";
    if (term == "$")        return "end of file";
    return "'" + term + "'";
}

} // namespace

void Parser::syntaxError(const Token& tok, const std::string& detail) {
    std::string found = (tok.type == TokenType::END_OF_FILE) ? "end of file" : "'" + tok.lexeme + "'";
    diag_.error("parser", tok.line, tok.col, "syntax error: unexpected " + found + ", " + detail);
}

std::unique_ptr<ParseNode> Parser::parse(const std::vector<Token>& toks, std::ostream* trace) {
    productionsApplied_ = 0;
    auto root = std::make_unique<ParseNode>();
    root->symbol = g_.startSymbol();

    std::vector<ParseNode*> stack{root.get()};
    size_t pos = 0;
    int step = 1;

    while (!stack.empty()) {
        ParseNode* top = stack.back();
        stack.pop_back();
        const Token& tok = toks[pos];
        const std::string a = tok.terminal();

        if (top->terminal) {
            if (top->symbol != a) {
                syntaxError(tok, "expected " + display(top->symbol));
                return nullptr;
            }
            top->lexeme = tok.lexeme;
            top->line = tok.line;
            top->col = tok.col;
            if (trace) *trace << step++ << "\tmatch\t" << top->symbol << "\t'" << tok.lexeme << "'\n";
            ++pos;
        } else {
            const Production* p = g_.lookup(top->symbol, a);
            if (!p) {
                auto exp = g_.expected(top->symbol);
                std::string list;
                size_t shown = std::min<size_t>(exp.size(), 10);
                for (size_t i = 0; i < shown; ++i) list += (i ? ", " : "") + display(exp[i]);
                if (exp.size() > shown) list += ", ...";
                syntaxError(tok, "expected one of: " + list);
                return nullptr;
            }
            top->production = p->id;
            ++productionsApplied_;
            if (trace) {
                *trace << step++ << "\texpand\t" << p->id << ": " << p->lhs << " ->";
                if (p->rhs.empty()) *trace << " eps";
                for (const auto& s : p->rhs) *trace << " " << s;
                *trace << "\t(lookahead " << a << ")\n";
            }
            if (p->rhs.empty()) {
                auto e = std::make_unique<ParseNode>();
                e->symbol = "eps";
                e->terminal = true;
                top->children.push_back(std::move(e));
                continue;
            }
            for (const auto& s : p->rhs) {
                auto n = std::make_unique<ParseNode>();
                n->symbol = s;
                n->terminal = !g_.isNonTerminal(s);
                top->children.push_back(std::move(n));
            }
            for (size_t i = top->children.size(); i-- > 0;) stack.push_back(top->children[i].get());
        }
    }

    if (toks[pos].type != TokenType::END_OF_FILE) {
        syntaxError(toks[pos], "expected end of file");
        return nullptr;
    }
    if (!validateProgram(*root, toks[pos])) return nullptr;
    return root;
}

bool Parser::validateProgram(const ParseNode& root, const Token& eof) {
    int mains = 0;
    std::vector<const ParseNode*> work{&root};
    while (!work.empty()) {
        const ParseNode* n = work.back();
        work.pop_back();
        if (n->symbol == "ITEM" && !n->children.empty() && n->children[0]->symbol == "shuru") ++mains;
        for (const auto& c : n->children) work.push_back(c.get());
    }
    if (mains == 1) return true;
    diag_.error("parser", eof.line, eof.col,
                mains == 0 ? "program has no main block (a top-level 'shuru ... khatam')"
                           : "program has more than one main block (found " + std::to_string(mains) + ")");
    return false;
}

void Parser::dumpTree(std::ostream& os, const ParseNode& n, int depth) {
    os << std::string(static_cast<size_t>(depth) * 2, ' ');
    if (n.symbol == "eps") os << "eps\n";
    else if (n.terminal)   os << "'" << n.lexeme << "' (" << n.symbol << ") @" << n.line << ":" << n.col << "\n";
    else                   os << n.symbol << "\n";
    for (const auto& c : n.children) dumpTree(os, *c, depth + 1);
}

} // namespace citu