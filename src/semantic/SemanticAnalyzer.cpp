#include "semantic/SemanticAnalyzer.h"

#include <ostream>
#include <vector>

namespace citu {
namespace {

struct Scope {
    size_t id;
    size_t parent;
    std::string kind;
};

struct Symbol {
    size_t scope;
    std::string name;
    std::string type;
    int line;
    int col;
};

const ParseNode* child(const ParseNode& node, const std::string& symbol) {
    for (const auto& item : node.children)
        if (item->symbol == symbol) return item.get();
    return nullptr;
}

std::string declarationType(const ParseNode& node) {
    const ParseNode* type = child(node, "PTYPE");
    if (!type || type->children.empty()) return "";
    return type->children.front()->lexeme;
}

void collect(const ParseNode& node, size_t scope, std::vector<Scope>& scopes,
             std::vector<Symbol>& symbols) {
    if (node.symbol == "ITEM" || node.symbol == "STMT") {
        std::string type = declarationType(node);
        const ParseNode* name = child(node, "id");
        if (!type.empty() && name)
            symbols.push_back({scope, name->lexeme, type, name->line, name->col});
    }

    size_t childScope = scope;
    if (node.symbol == "ITEM" && !node.children.empty() &&
        node.children.front()->lexeme == "shuru") {
        childScope = scopes.size();
        scopes.push_back({childScope, scope, "main"});
    } else if (node.symbol == "BLOCK") {
        childScope = scopes.size();
        scopes.push_back({childScope, scope, "block"});
    }

    for (const auto& item : node.children)
        collect(*item, childScope, scopes, symbols);
}

} // namespace

void SemanticAnalyzer::writeSymbols(const ParseNode& root, const std::string& sourceName,
                                    std::ostream& out) {
    std::vector<Scope> scopes{{0, 0, "global"}};
    std::vector<Symbol> symbols;
    collect(root, 0, scopes, symbols);

    out << "# CITU symbol table v1\n# source: " << sourceName
        << "\n# scope\tid\tparent\tkind\n";
    for (const auto& scope : scopes)
        out << "scope\t" << scope.id << '\t'
            << (scope.id == 0 ? "-" : std::to_string(scope.parent))
            << '\t' << scope.kind << '\n';
    out << "# symbol\tscope\tname\ttype\tline\tcol\n";
    for (const auto& symbol : symbols)
        out << "symbol\t" << symbol.scope << '\t' << symbol.name << '\t'
            << symbol.type << '\t' << symbol.line << '\t' << symbol.col << '\n';
}

} // namespace citu
