#include "semantic/SemanticAnalyzer.h"

#include <ostream>
#include <map>
#include <sstream>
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
    std::string kind = "variable";
    std::string signature;
};

struct FieldInfo { std::string type; size_t id; int line; int col; };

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

void collectNodes(const ParseNode& node, const std::string& symbol,
                  std::vector<const ParseNode*>& result) {
    if (node.symbol == symbol) result.push_back(&node);
    for (const auto& item : node.children) collectNodes(*item, symbol, result);
}
void collectArguments(const ParseNode& node, std::vector<const ParseNode*>& result) {
    if (const ParseNode* value = child(node, "EXPR")) result.push_back(value);
    if (const ParseNode* tail = child(node, "ARGS_TAIL")) collectArguments(*tail, result);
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

std::string functionReturnType(const ParseNode& node) {
    const ParseNode* result = child(node, "RTYPE");
    if (!result) return "";
    if (const ParseNode* type = child(*result, "PTYPE"); type && !type->children.empty())
        return type->children.front()->lexeme;
    return child(*result, "void") ? "void" : "";
}

bool startsWith(const ParseNode& node, const std::string& lexeme) {
    return !node.children.empty() && node.children.front()->lexeme == lexeme;
}

class Analyzer {
public:
    Analyzer(const std::string& sourceName, DiagnosticList& diagnostics, std::ostream& out,
             std::ostream* typed = nullptr)
        : sourceName_(sourceName), diagnostics_(diagnostics), out_(out), typed_(typed),
          scopes_{{0, 0, "global", {}}} {}

    bool run(const ParseNode& root) {
        predeclare(root);
        validateFieldTypes();
        visit(root, 0, nullptr);
        if (diagnostics_.hasErrors()) return false;
        writeSymbols();
        if (typed_) writeTyped(root);
        return true;
    }

private:
    std::string sourceName_;
    DiagnosticList& diagnostics_;
    std::ostream& out_;
    std::ostream* typed_;
    std::vector<Scope> scopes_;
    std::vector<Symbol> symbols_;
    std::map<std::string, std::map<std::string, FieldInfo>> fields_;
    std::unordered_map<const ParseNode*, size_t> bindings_;
    std::unordered_map<const ParseNode*, std::string> types_;
    std::string currentReturnType_;

    static bool numeric(const std::string& type) {
        return type == "int" || type == "char" || type == "float";
    }
    static bool assignable(const std::string& to, const std::string& from) {
        if (to == from) return true;
        return (to == "float" && (from == "int" || from == "char")) ||
               (to == "int" && from == "char");
    }

    void typeError(const ParseNode& at, const std::string& message) {
        diagnostics_.error("semantic", at.line, at.col, message);
    }

    std::string infer(const ParseNode& node, size_t scope) {
        auto cached = types_.find(&node);
        if (cached != types_.end()) return cached->second;
        std::string result;
        if (node.terminal) {
            if (node.symbol == "intlit") result = "int";
            else if (node.symbol == "floatlit") result = "float";
            else if (node.symbol == "charlit") result = "char";
            else if (node.symbol == "strlit") result = "string";
            else if (node.symbol == "sach" || node.symbol == "jhoot") result = "bool";
        } else if (node.symbol == "PRIMARY") {
            if (child(node, "intlit")) result = "int";
            else if (child(node, "floatlit")) result = "float";
            else if (child(node, "charlit")) result = "char";
            else if (child(node, "strlit")) result = "string";
            else if (child(node, "sach") || child(node, "jhoot")) result = "bool";
            else if (const ParseNode* id = child(node, "id")) {
                const ParseNode* suffixExpr = child(node, "ID_EXPR");
                const Symbol* sym = nullptr;
                if (lookup(scope, id->lexeme, sym)) {
                    if (suffixExpr && startsWith(*suffixExpr, "(")) {
                        if (sym->kind != "function") typeError(*id, "'" + id->lexeme + "' is not a function");
                        else {
                            const size_t bar = sym->signature.find('|');
                            result = sym->signature.substr(0, bar);
                            const ParseNode* args = child(*suffixExpr, "ARGS");
                            std::vector<const ParseNode*> expressions;
                            if (args) collectArguments(*args, expressions);
                            const std::string parameters = bar == std::string::npos ? "" : sym->signature.substr(bar + 1);
                            std::vector<std::string> expected;
                            std::istringstream in(parameters);
                            std::string t;
                            while (std::getline(in, t, ',')) if (!t.empty()) expected.push_back(t);
                            if (expressions.size() != expected.size())
                                typeError(*id, "function '" + id->lexeme + "' expects " + std::to_string(expected.size()) + " argument(s)");
                            for (size_t i = 0; i < expressions.size(); ++i) {
                                const std::string actual = infer(*expressions[i], scope);
                                if (i < expected.size() && !assignable(expected[i], actual))
                                    typeError(*expressions[i], "argument type '" + actual + "' is not compatible with '" + expected[i] + "'");
                            }
                        }
                    } else {
                        result = sym->type;
                        if (const ParseNode* suffix = child(*suffixExpr, "SUFFIX")) {
                            if (startsWith(*suffix, "[")) {
                                const ParseNode* index = child(*suffix, "EXPR");
                                if (index && infer(*index, scope) != "int") typeError(*index, "array index must have type int");
                                if (result.size() >= 2 && result.substr(result.size() - 2) == "[]") result.resize(result.size() - 2);
                                else typeError(*id, "indexing a non-array value");
                            } else if (startsWith(*suffix, ".")) {
                                const ParseNode* member = child(*suffix, "id");
                                const std::string tag = result.rfind("struct ", 0) == 0 ? result.substr(7) : "";
                                auto record = fields_.find(tag);
                                if (tag.empty() || record == fields_.end() || !member || !record->second.count(member->lexeme)) {
                                    if (member) typeError(*member, "unknown field '" + member->lexeme + "' in " + (tag.empty() ? "non-struct value" : "struct " + tag));
                                } else {
                                    const FieldInfo& field = record->second.at(member->lexeme);
                                    bindings_[member] = field.id;
                                    result = field.type;
                                }
                            }
                        }
                    }
                }
            } else if (const ParseNode* expr = child(node, "EXPR")) result = infer(*expr, scope);
        } else if (node.symbol == "UNARY") {
            if (!node.children.empty() && node.children.front()->lexeme == "-") {
                result = infer(*node.children.back(), scope);
                if (!numeric(result)) typeError(node, "unary '-' requires a numeric operand");
            } else if (!node.children.empty() && node.children.front()->lexeme == "nahi") {
                result = infer(*node.children.back(), scope);
                if (result != "bool") typeError(node, "'nahi' requires a bool operand");
                result = "bool";
            } else if (!node.children.empty()) result = infer(*node.children.front(), scope);
        } else if (node.symbol == "OR_TAIL" || node.symbol == "AND_TAIL" ||
                   node.symbol == "REL_TAIL" || node.symbol == "ARITH_TAIL" ||
                   node.symbol == "TERM_TAIL") {
            if (node.children.empty() || node.children.front()->symbol == "eps") return "";
            std::string op = node.children.front()->lexeme;
            if (node.symbol == "REL_TAIL") {
                const ParseNode* relop = child(node, "REL_OP");
                if (relop && !relop->children.empty()) op = relop->children.front()->lexeme;
            }
            const ParseNode* rhs = nullptr;
            const ParseNode* tail = nullptr;
            if (node.symbol == "REL_TAIL") rhs = child(node, "ARITH");
            for (size_t i = 1; i < node.children.size(); ++i) {
                if (node.symbol == "REL_TAIL") break;
                if (!node.children[i]->terminal && node.children[i]->symbol != "eps") {
                    if (!rhs) rhs = node.children[i].get(); else tail = node.children[i].get();
                }
            }
            const std::string right = rhs ? infer(*rhs, scope) : "";
            if (op == "aur" || op == "ya") {
                if (right != "bool") typeError(*rhs, "logical operators require bool operands");
                result = "bool";
            } else if (op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=") {
                if (op == "<" || op == ">" || op == "<=" || op == ">=") {
                    if (!numeric(right)) typeError(*rhs, "ordering comparison requires numeric operands");
                }
                result = "bool";
            } else {
                if (!numeric(right)) typeError(*rhs, "arithmetic operators require numeric operands");
                if (op == "%" && right != "int") typeError(*rhs, "'%' requires int operands");
                result = right == "float" ? "float" : (right == "char" ? "int" : right);
            }
            if (tail) {
                const std::string rest = infer(*tail, scope);
                if (!rest.empty()) {
                    if (node.symbol == "REL_TAIL") result = "bool";
                    else if (node.symbol == "OR_TAIL" || node.symbol == "AND_TAIL") result = "bool";
                    else result = result == "float" || rest == "float" ? "float" : "int";
                }
            }
        } else if (node.symbol == "OR_EXPR" || node.symbol == "AND_EXPR" ||
                   node.symbol == "REL_EXPR" || node.symbol == "ARITH" || node.symbol == "TERM") {
            const ParseNode* first = nullptr;
            const ParseNode* tail = nullptr;
            for (const auto& c : node.children) if (!c->terminal && c->symbol != "eps") {
                if (!first) first = c.get(); else tail = c.get();
            }
            result = first ? infer(*first, scope) : "";
            if (tail) {
                const std::string rhs = infer(*tail, scope);
                if (rhs.empty()) {
                    // No operator at this precedence level.
                } else if (node.symbol == "OR_EXPR" || node.symbol == "AND_EXPR") {
                    if (result != "bool" || rhs != "bool") typeError(node, "logical operators require bool operands");
                    result = "bool";
                } else if (node.symbol == "REL_EXPR") {
                    const ParseNode* relop = child(*tail, "REL_OP");
                    const ParseNode* rightNode = child(*tail, "ARITH");
                    const std::string rightType = rightNode ? infer(*rightNode, scope) : "";
                    const std::string op = relop && !relop->children.empty() ? relop->children.front()->lexeme : "";
                    if (op == "<" || op == ">" || op == "<=" || op == ">=") {
                        if (!numeric(result) || !numeric(rightType)) typeError(node, "ordering comparison requires numeric operands");
                    } else if (!(result == rightType || (numeric(result) && numeric(rightType)))) {
                        typeError(node, "equality operands must have compatible types");
                    }
                    result = "bool";
                } else {
                    if (!numeric(result) || !numeric(rhs)) typeError(node, "arithmetic operators require numeric operands");
                    if (node.symbol == "TERM" && !tail->children.empty() &&
                        tail->children.front()->lexeme == "%" && (result != "int" || rhs != "int"))
                        typeError(*tail->children.front(), "'%' requires int operands");
                    result = result == "float" || rhs == "float" ? "float" : "int";
                }
            }
        } else if (node.symbol == "NOT_EXPR") {
            if (startsWith(node, "nahi")) {
                result = node.children.size() > 1 ? infer(*node.children[1], scope) : "";
                if (result != "bool") typeError(node, "'nahi' requires a bool operand");
                result = "bool";
            } else if (!node.children.empty()) result = infer(*node.children.front(), scope);
        } else if (node.symbol == "EXPR" || node.symbol == "ID_EXPR") {
            for (const auto& c : node.children) {
                if (!c->terminal && c->symbol != "eps") { result = infer(*c, scope); break; }
            }
        } else {
            for (const auto& c : node.children) if (!c->terminal && c->symbol != "eps") {
                result = infer(*c, scope);
                if (!result.empty()) break;
            }
        }
        if (!result.empty()) types_[&node] = result;
        return result;
    }
    size_t newScope(size_t parent, const std::string& kind) {
        size_t id = scopes_.size();
        scopes_.push_back({id, parent, kind, {}});
        return id;
    }

    void declare(size_t scope, const ParseNode& name, const std::string& type,
                 const std::string& kind = "variable", const std::string& signature = "") {
        auto inserted = scopes_[scope].names.emplace(name.lexeme, symbols_.size());
        if (!inserted.second) {
            diagnostics_.error("semantic", name.line, name.col,
                               "duplicate declaration of '" + name.lexeme + "'");
            return;
        }
        symbols_.push_back({scope, name.lexeme, type, name.line, name.col, kind, signature});
    }

    void predeclare(const ParseNode& root) {
        const ParseNode* items = child(root, "ITEMS");
        if (!items) return;
        std::vector<const ParseNode*> topItems;
        collectNodes(*items, "ITEM", topItems);
        for (const ParseNode* item : topItems) {
            const ParseNode* name = child(*item, "id");
            if (!name) continue;
            if (child(*item, "kaam")) {
                const std::string result = functionReturnType(*item);
                std::string params;
                if (const ParseNode* list = child(*item, "PARAMS")) {
                    std::vector<const ParseNode*> declarations;
                    collectNodes(*list, "PARAM", declarations);
                    for (const ParseNode* p : declarations) {
                        if (!params.empty()) params += ',';
                        params += declarationType(*p);
                    }
                }
                declare(0, *name, "function", "function", result + "|" + params);
            } else if (child(*item, "PTYPE")) {
                std::string type = declarationType(*item);
                if (const ParseNode* rest = child(*item, "DECL_REST"); rest && startsWith(*rest, "[")) type += "[]";
                declare(0, *name, type);
            } else if (child(*item, "struct")) {
                declare(0, *name, "struct-tag", "type");
                fields_[name->lexeme];
                const ParseNode* def = child(*item, "STRUCT_ITEM");
                const ParseNode* list = def ? child(*def, "FIELDS") : nullptr;
                if (list) {
                    std::vector<const ParseNode*> fields;
                    collectNodes(*list, "FIELD", fields);
                    for (const ParseNode* field : fields) {
                        const auto ids = children(*field, "id");
                        if (ids.empty()) continue;
                        std::string type = declarationType(*field);
                        const ParseNode* rest = child(*field, "FIELD_REST");
                        if (rest && startsWith(*rest, "[")) {
                            type += "[]";
                            const ParseNode* size = child(*rest, "intlit");
                            bool positive = false;
                            if (size) for (char c : size->lexeme) if (c != '0') positive = true;
                            if (size && !positive) typeError(*size, "array size must be positive");
                        }
                        const size_t id = symbols_.size();
                        symbols_.push_back({0, ids.back()->lexeme, type, ids.back()->line,
                                            ids.back()->col, "field", ""});
                        auto inserted = fields_[name->lexeme].emplace(ids.back()->lexeme,
                            FieldInfo{type, id, ids.back()->line, ids.back()->col});
                        if (!inserted.second)
                            diagnostics_.error("semantic", ids.back()->line, ids.back()->col,
                                "duplicate field '" + ids.back()->lexeme + "' in struct '" + name->lexeme + "'");
                    }
                }
            }
        }
    }

    void validateFieldTypes() {
        for (const auto& record : fields_) for (const auto& field : record.second) {
            const std::string& type = field.second.type;
            if (type.rfind("struct ", 0) != 0) continue;
            std::string tag = type.substr(7);
            if (tag.size() >= 2 && tag.substr(tag.size() - 2) == "[]") tag.resize(tag.size() - 2);
            auto symbol = scopes_[0].names.find(tag);
            if (symbol == scopes_[0].names.end() || symbols_[symbol->second].kind != "type")
                diagnostics_.error("semantic", field.second.line, field.second.col,
                                   "use of undeclared struct tag '" + tag + "'");
        }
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

    void validateStructTag(size_t scope, const ParseNode& tag) {
        const Symbol* symbol = nullptr;
        if (!lookup(scope, tag.lexeme, symbol) || symbol->kind != "type")
            diagnostics_.error("semantic", tag.line, tag.col,
                               "use of undeclared struct tag '" + tag.lexeme + "'");
    }

    const Symbol* checkName(size_t scope, const ParseNode& name, bool functionCall = false) {
        const Symbol* found = nullptr;
        if (!lookup(scope, name.lexeme, found)) {
            diagnostics_.error("semantic", name.line, name.col,
                               "use of undeclared " +
                               std::string(functionCall ? "function '" : "name '") +
                               name.lexeme + "'");
        } else if (functionCall && found->type != "function") {
            diagnostics_.error("semantic", name.line, name.col,
                               "'" + name.lexeme + "' is not a function");
        } else if (!functionCall && found->kind == "function") {
            diagnostics_.error("semantic", name.line, name.col,
                               "function '" + name.lexeme + "' used without a call");
        } else bindings_[&name] = static_cast<size_t>(found - symbols_.data());
        return found;
    }

    void checkCall(size_t scope, const ParseNode& name, const ParseNode* args) {
        const Symbol* function = checkName(scope, name, true);
        if (!function || function->kind != "function") return;
        const size_t bar = function->signature.find('|');
        const std::string parameterText = bar == std::string::npos ? "" : function->signature.substr(bar + 1);
        std::vector<std::string> expected;
        std::istringstream input(parameterText);
        std::string type;
        while (std::getline(input, type, ',')) if (!type.empty()) expected.push_back(type);
        std::vector<const ParseNode*> actuals;
        if (args) collectArguments(*args, actuals);
        if (actuals.size() != expected.size())
            typeError(name, "function '" + name.lexeme + "' expects " + std::to_string(expected.size()) + " argument(s)");
        for (size_t i = 0; i < actuals.size(); ++i) {
            const std::string actual = infer(*actuals[i], scope);
            if (i < expected.size() && !assignable(expected[i], actual))
                typeError(*actuals[i], "argument type '" + actual + "' is not compatible with '" + expected[i] + "'");
        }
    }

    bool blockReturns(const ParseNode& block) const {
        const ParseNode* statements = child(block, "STMTS");
        while (statements && !statements->children.empty() && statements->children.front()->symbol != "eps") {
            const ParseNode* statement = child(*statements, "STMT");
            if (statement && statementReturns(*statement)) return true;
            statements = child(*statements, "STMTS");
        }
        return false;
    }

    bool branchReturns(const ParseNode& branch) const {
        if (startsWith(branch, "agar")) {
            const auto blocks = children(branch, "BLOCK");
            const ParseNode* otherwise = child(branch, "ELSE_PART");
            return !blocks.empty() && otherwise && branchReturns(*blocks.front()) && branchReturns(*otherwise);
        }
        if (const ParseNode* block = child(branch, "BLOCK")) return blockReturns(*block);
        if (const ParseNode* nested = child(branch, "ELSE_BODY")) return branchReturns(*nested);
        return false;
    }

    bool statementReturns(const ParseNode& statement) const {
        if (startsWith(statement, "wapas")) return true;
        if (startsWith(statement, "agar")) {
            const auto blocks = children(statement, "BLOCK");
            const ParseNode* otherwise = child(statement, "ELSE_PART");
            return !blocks.empty() && otherwise && blockReturns(*blocks.front()) && branchReturns(*otherwise);
        }
        if (const ParseNode* nested = child(statement, "BLOCK")) return blockReturns(*nested);
        return false;
    }

    std::string validateLvalue(size_t scope, const ParseNode& name, const ParseNode* suffix) {
        const Symbol* symbol = nullptr;
        if (!lookup(scope, name.lexeme, symbol)) return ""; // The name pass reports this.
        if (symbol->kind == "function" || symbol->kind == "type") {
            typeError(name, "'" + name.lexeme + "' is not a variable");
            return "";
        }
        std::string type = symbol->type;
        while (suffix && !suffix->children.empty() && suffix->children.front()->symbol != "eps") {
            if (startsWith(*suffix, "[")) {
                const ParseNode* index = child(*suffix, "EXPR");
                if (index && infer(*index, scope) != "int") typeError(*index, "array index must have type int");
                if (type.size() >= 2 && type.substr(type.size() - 2) == "[]") type.resize(type.size() - 2);
                else typeError(name, "indexing a non-array value");
            } else if (startsWith(*suffix, ".")) {
                const ParseNode* member = child(*suffix, "id");
                const std::string tag = type.rfind("struct ", 0) == 0 ? type.substr(7) : "";
                const auto record = fields_.find(tag);
                if (tag.empty() || record == fields_.end() || !member || !record->second.count(member->lexeme)) {
                    if (member) typeError(*member, "unknown struct field");
                    return "";
                }
                const FieldInfo& field = record->second.at(member->lexeme);
                bindings_[member] = field.id;
                type = field.type;
            }
            suffix = child(*suffix, "SUFFIX");
        }
        return type;
    }

    void visit(const ParseNode& node, size_t scope, const ParseNode* parent) {
        if (node.symbol == "ITEM") {
            const ParseNode* name = child(node, "id");
            if (child(node, "kaam") && name) { /* predeclared */ }
            else if (child(node, "PTYPE") && name) {
                if (scope != 0) {
                    std::string type = declarationType(node);
                    if (const ParseNode* rest = child(node, "DECL_REST"); rest && startsWith(*rest, "[")) type += "[]";
                    declare(scope, *name, type);
                }
            }
            else if (child(node, "struct") && name && !child(node, "STRUCT_ITEM")) {
                const auto names = children(node, "id");
                if (names.size() > 1) declare(scope, *names.back(), "struct " + names.front()->lexeme);
            }
        } else if (node.symbol == "STMT") {
            std::string type = declarationType(node);
            const auto names = children(node, "id");
            if (child(node, "struct") && names.size() > 1) validateStructTag(scope, *names.front());
            if (const ParseNode* rest = child(node, "DECL_REST"); rest && startsWith(*rest, "[")) type += "[]";
            if (!type.empty() && !names.empty()) declare(scope, *names.back(), type);
        } else if (node.symbol == "PARAM") {
            const std::string type = declarationType(node);
            const auto names = children(node, "id");
            if (child(node, "struct") && names.size() > 1) validateStructTag(scope, *names.front());
            if (!type.empty() && !names.empty()) declare(scope, *names.back(), type, "parameter");
        } else if (node.symbol == "FOR_INIT" && child(node, "PTYPE")) {
            const std::string type = declarationType(node);
            const ParseNode* name = child(node, "id");
            if (name) declare(scope, *name, type);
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

        if (node.symbol == "EXPR") (void)infer(node, childScope);
        if (node.symbol == "STMT") {
            if (startsWith(node, "agar") || startsWith(node, "jabtak")) {
                if (const ParseNode* condition = child(node, "EXPR")) {
                    const std::string t = infer(*condition, childScope);
                    if (t != "bool") typeError(*condition, "condition must have type bool");
                }
            }
            if (const ParseNode* rest = child(node, "DECL_REST")) {
                if (const ParseNode* value = child(*rest, "EXPR")) {
                    const std::string to = declarationType(node), from = infer(*value, childScope);
                    if (!assignable(to, from)) typeError(*value, "cannot initialize '" + to + "' with '" + from + "'");
                }
                if (startsWith(*rest, "[")) {
                    const ParseNode* size = child(*rest, "intlit");
                    bool positive = false;
                    if (size) for (char c : size->lexeme) if (c != '0') positive = true;
                    if (size && !positive) typeError(*size, "array size must be positive");
                }
            }
            if (const ParseNode* assignment = child(node, "ID_STMT")) {
                const ParseNode* value = child(*assignment, "EXPR");
                const auto names = children(node, "id");
                if (value && !names.empty()) {
                    const std::string to = validateLvalue(childScope, *names.front(), child(*assignment, "SUFFIX"));
                    if (!to.empty()) {
                        const std::string from = infer(*value, childScope);
                        if (!assignable(to, from)) typeError(*value, "cannot assign '" + from + "' to '" + to + "'");
                    }
                }
            }
            if (startsWith(node, "padho")) {
                const auto names = children(node, "id");
                if (!names.empty()) (void)validateLvalue(childScope, *names.front(), child(node, "SUFFIX"));
            }
            if (startsWith(node, "wapas")) {
                const ParseNode* returned = child(node, "RET_VAL");
                const ParseNode* value = returned ? child(*returned, "EXPR") : nullptr;
                if (currentReturnType_ == "void" && value)
                    typeError(*value, "void function cannot return a value");
                else if (currentReturnType_ != "void" && !value)
                    typeError(node, "non-void function must return a value");
                else if (value && !assignable(currentReturnType_, infer(*value, childScope)))
                    typeError(*value, "return value has incompatible type");
            }
        }
        if (node.symbol == "ITEM" && child(node, "PTYPE")) {
            if (const ParseNode* rest = child(node, "DECL_REST")) {
                if (const ParseNode* value = child(*rest, "EXPR")) {
                    const std::string from = infer(*value, childScope);
                    if (!assignable(declarationType(node), from))
                        typeError(*value, "cannot initialize '" + declarationType(node) + "' with '" + from + "'");
                }
                if (startsWith(*rest, "[")) {
                    const ParseNode* size = child(*rest, "intlit");
                    bool positive = false;
                    if (size) for (char c : size->lexeme) if (c != '0') positive = true;
                    if (size && !positive) typeError(*size, "array size must be positive");
                }
            }
        }
        if (node.symbol == "FOR_INIT" || node.symbol == "FOR_UPDATE") {
            if (const ParseNode* value = child(node, "EXPR")) {
                const auto names = children(node, "id");
                if (!names.empty()) {
                    const std::string to = validateLvalue(childScope, *names.front(), child(node, "SUFFIX"));
                    if (!to.empty() && !assignable(to, infer(*value, childScope)))
                        typeError(*value, "incompatible value in loop assignment");
                }
            }
        }

        if (node.symbol == "id" && node.terminal && parent) {
            if (parent->symbol == "PRIMARY") {
                const ParseNode* expression = child(*parent, "ID_EXPR");
                if (expression && startsWith(*expression, "("))
                    (void)checkName(scope, node, true);
                else {
                    const Symbol* symbol = checkName(scope, node);
                    (void)symbol;
                }
            } else if (parent->symbol == "STMT") {
                if (child(*parent, "PTYPE") || child(*parent, "struct")) {
                    // This is a declared name or a struct type name.
                } else if (startsWith(*parent, "padho")) {
                    checkName(scope, node);
                } else {
                    const ParseNode* statement = child(*parent, "ID_STMT");
                    if (statement && startsWith(*statement, "("))
                        checkCall(scope, node, child(*statement, "ARGS"));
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

        const std::string previousReturn = currentReturnType_;
        if (node.symbol == "ITEM" && child(node, "kaam")) {
            currentReturnType_ = functionReturnType(node);
            const ParseNode* body = child(node, "BLOCK");
            const ParseNode* name = child(node, "id");
            if (currentReturnType_ != "void" && body && !blockReturns(*body) && name)
                typeError(*name, "not all control paths return a value");
        }
        for (const auto& item : node.children)
            visit(*item, childScope, &node);
        currentReturnType_ = previousReturn;
    }

    void writeSymbols() {
        out_ << "# CITU symbol table v2\n# source: " << sourceName_
              << "\n# scope\tid\tparent\tkind\n";
        for (const auto& scope : scopes_)
            out_ << "scope\t" << scope.id << '\t'
                 << (scope.id == 0 ? "-" : std::to_string(scope.parent))
                 << '\t' << scope.kind << '\n';
        out_ << "# symbol\tscope\tname\ttype\tline\tcol\tid\tkind\n";
        for (size_t id = 0; id < symbols_.size(); ++id) {
            const auto& symbol = symbols_[id];
            out_ << "symbol\t" << symbol.scope << '\t' << symbol.name << '\t'
                 << symbol.type << '\t' << symbol.line << '\t' << symbol.col << '\t'
                 << id << '\t' << symbol.kind << '\n';
            if (symbol.kind == "function") {
                const size_t bar = symbol.signature.find('|');
                out_ << "function\t" << id << '\t' << symbol.signature.substr(0, bar)
                     << '\t' << (bar == std::string::npos ? "" : symbol.signature.substr(bar + 1)) << '\n';
            }
        }
        for (const auto& record : fields_) {
            const auto owner = scopes_[0].names.find(record.first);
            if (owner == scopes_[0].names.end()) continue;
            out_ << "struct\t" << owner->second << '\t' << record.first << '\n';
            for (const auto& field : record.second)
                out_ << "field\t" << owner->second << '\t' << field.second.id << '\t'
                     << field.first << '\t' << field.second.type << '\t'
                     << field.second.line << '\t' << field.second.col << '\n';
        }
    }

    void writeTypedNode(std::ostream& out, const ParseNode& node, int depth) const {
        out << std::string(static_cast<size_t>(depth) * 2, ' ');
        if (node.symbol == "eps") out << "eps";
        else if (node.terminal) {
            out << "'" << node.lexeme << "' (" << node.symbol << ") @" << node.line << ":" << node.col;
            auto binding = bindings_.find(&node);
            if (binding != bindings_.end()) {
                const auto& s = symbols_[binding->second];
                out << " [symbol=" << binding->second << " type=" << s.type << "]";
            }
        } else out << node.symbol;
        auto type = types_.find(&node);
        if (type != types_.end() && !node.terminal) out << " [type=" << type->second << "]";
        out << '\n';
        for (const auto& c : node.children) writeTypedNode(out, *c, depth + 1);
    }

    void writeTyped(const ParseNode& root) const {
        *typed_ << "# CITU typed AST v1\n# source: " << sourceName_ << '\n';
        writeTypedNode(*typed_, root, 0);
    }
};

} // namespace

bool SemanticAnalyzer::writeSymbols(const ParseNode& root, const std::string& sourceName,
                                    std::ostream& out, DiagnosticList& diagnostics) {
    Analyzer analyzer(sourceName, diagnostics, out);
    return analyzer.run(root);
}

bool SemanticAnalyzer::writeArtifacts(const ParseNode& root, const std::string& sourceName,
                                      std::ostream& symbols, std::ostream& typed,
                                      DiagnosticList& diagnostics) {
    Analyzer analyzer(sourceName, diagnostics, symbols, &typed);
    return analyzer.run(root);
}

} // namespace citu
