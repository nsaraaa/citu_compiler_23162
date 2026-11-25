#include "semantic/SemanticAnalyzer.h"

#include <ostream>
#include <unordered_map>
#include <vector>

namespace citu {
namespace {

struct Scope {
    size_t id;
    size_t parent;
    std::string kind;
    std::unordered_map<std::string, size_t> names;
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

std::vector<const ParseNode*> children(const ParseNode& node, const std::string& symbol) {
    std::vector<const ParseNode*> result;
    for (const auto& item : node.children)
        if (item->symbol == symbol) result.push_back(item.get());
    return result;
}

std::string declarationType(const ParseNode& node) {
    if (const ParseNode* type = child(node, "PTYPE")) {
        if (!type->children.empty()) return type->children.front()->lexeme;
    }
    if (const ParseNode* tag = child(node, "struct")) {
        const auto names = children(node, "id");
        if (!names.empty()) return "struct " + names.front()->lexeme;
    }
    return "";
}

bool startsWith(const ParseNode& node, const std::string& lexeme) {
    return !node.children.empty() && node.children.front()->lexeme == lexeme;
}

class Analyzer {
public:
    Analyzer(const std::string& sourceName, DiagnosticList& diagnostics, std::ostream& out)
        : sourceName_(sourceName), diagnostics_(diagnostics), out_(out),
          scopes_{{0, 0, "global", {}}} {}

    bool run(const ParseNode& root) {
        visit(root, 0, nullptr);
        if (diagnostics_.hasErrors()) return false;
        writeSymbols();
        return true;
    }

private:
    std::string sourceName_;
    DiagnosticList& diagnostics_;
    std::ostream& out_;
    std::vector<Scope> scopes_;
    std::vector<Symbol> symbols_;

    size_t newScope(size_t parent, const std::string& kind) {
        size_t id = scopes_.size();
        scopes_.push_back({id, parent, kind, {}});
        return id;
    }

    void declare(size_t scope, const ParseNode& name, const std::string& type) {
        auto inserted = scopes_[scope].names.emplace(name.lexeme, symbols_.size());
        if (!inserted.second) {
            diagnostics_.error("semantic", name.line, name.col,
                               "duplicate declaration of '" + name.lexeme + "'");
            return;
        }
        symbols_.push_back({scope, name.lexeme, type, name.line, name.col});
    }

    bool lookup(size_t scope, const std::string& name, const Symbol*& found) const {
        for (size_t current = scope;; current = scopes_[current].parent) {
            auto item = scopes_[current].names.find(name);
            if (item != scopes_[current].names.end()) {
                found = &symbols_[item->second];
                return true;
            }
            if (current == 0) return false;
        }
    }

    void checkName(size_t scope, const ParseNode& name, bool functionCall = false) {
        const Symbol* found = nullptr;
        if (!lookup(scope, name.lexeme, found)) {
            diagnostics_.error("semantic", name.line, name.col,
                               "use of undeclared " +
                               std::string(functionCall ? "function '" : "name '") +
                               name.lexeme + "'");
        } else if (functionCall && found->type != "function") {
            diagnostics_.error("semantic", name.line, name.col,
                               "'" + name.lexeme + "' is not a function");
        }
    }

    void visit(const ParseNode& node, size_t scope, const ParseNode* parent) {
        if (node.symbol == "ITEM") {
            const ParseNode* name = child(node, "id");
            if (child(node, "kaam") && name) declare(scope, *name, "function");
            else if (child(node, "PTYPE") && name)
                declare(scope, *name, declarationType(node));
        } else if (node.symbol == "STMT") {
            const std::string type = declarationType(node);
            const auto names = children(node, "id");
            if (!type.empty() && !names.empty()) declare(scope, *names.back(), type);
        } else if (node.symbol == "PARAM") {
            const std::string type = declarationType(node);
            const auto names = children(node, "id");
            if (!type.empty() && !names.empty()) declare(scope, *names.back(), type);
        } else if (node.symbol == "FOR_INIT" && child(node, "PTYPE")) {
            const std::string type = declarationType(node);
            const ParseNode* name = child(node, "id");
            if (name) declare(scope, *name, type);
        } else if (node.symbol == "STRUCT_ITEM" && parent &&
                   parent->symbol == "ITEM" && child(node, "id")) {
            const ParseNode* tag = child(*parent, "id");
            const ParseNode* name = child(node, "id");
            if (tag && name) declare(scope, *name, "struct " + tag->lexeme);
        }

        size_t childScope = scope;
        if (node.symbol == "ITEM" && startsWith(node, "shuru"))
            childScope = newScope(scope, "main");
        else if (node.symbol == "ITEM" && child(node, "kaam"))
            childScope = newScope(scope, "function");
        else if (node.symbol == "STMT" && startsWith(node, "liye"))
            childScope = newScope(scope, "loop");
        else if (node.symbol == "BLOCK" &&
                 !(parent && parent->symbol == "ITEM" && child(*parent, "kaam")))
            childScope = newScope(scope, "block");

        if (node.symbol == "id" && node.terminal && parent) {
            if (parent->symbol == "PRIMARY") {
                const ParseNode* expression = child(*parent, "ID_EXPR");
                if (expression && startsWith(*expression, "("))
                    checkName(scope, node, true);
                else checkName(scope, node);
            } else if (parent->symbol == "STMT") {
                if (child(*parent, "PTYPE") || child(*parent, "struct")) {
                    // This is a declared name or a struct type name.
                } else if (startsWith(*parent, "padho")) {
                    checkName(scope, node);
                } else {
                    const ParseNode* statement = child(*parent, "ID_STMT");
                    if (statement && startsWith(*statement, "("))
                        checkName(scope, node, true);
                    else checkName(scope, node);
                }
            } else if (parent->symbol == "FOR_INIT") {
                if (!child(*parent, "PTYPE")) checkName(scope, node);
            } else if (parent->symbol == "FOR_UPDATE" ||
                       parent->symbol == "padho") {
                checkName(scope, node);
            } else if (parent->symbol == "SUFFIX" ||
                       parent->symbol == "FIELD" ||
                       parent->symbol == "ITEM" ||
                       parent->symbol == "PARAM") {
                // Member names, type names, function names, and declarations are handled separately.
            }
        }

        for (const auto& item : node.children)
            visit(*item, childScope, &node);
    }

    void writeSymbols() {
        out_ << "# CITU symbol table v1\n# source: " << sourceName_
              << "\n# scope\tid\tparent\tkind\n";
        for (const auto& scope : scopes_)
            out_ << "scope\t" << scope.id << '\t'
                 << (scope.id == 0 ? "-" : std::to_string(scope.parent))
                 << '\t' << scope.kind << '\n';
        out_ << "# symbol\tscope\tname\ttype\tline\tcol\n";
        for (const auto& symbol : symbols_)
            out_ << "symbol\t" << symbol.scope << '\t' << symbol.name << '\t'
                 << symbol.type << '\t' << symbol.line << '\t' << symbol.col << '\n';
    }
};

} // namespace

bool SemanticAnalyzer::writeSymbols(const ParseNode& root, const std::string& sourceName,
                                    std::ostream& out, DiagnosticList& diagnostics) {
    Analyzer analyzer(sourceName, diagnostics, out);
    return analyzer.run(root);
}

} // namespace citu
