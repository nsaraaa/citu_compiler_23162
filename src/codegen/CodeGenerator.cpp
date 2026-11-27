#include "codegen/CodeGenerator.h"

#include <ostream>
#include <set>
#include <vector>

namespace citu {
namespace {

const ParseNode* child(const ParseNode& node, const std::string& symbol) {
    for (const auto& item : node.children)
        if (item->symbol == symbol) return item.get();
    return nullptr;
}

bool startsWith(const ParseNode& node, const std::string& text) {
    return !node.children.empty() && node.children.front()->lexeme == text;
}

class Generator {
public:
    Generator(const std::string& source, DiagnosticList& diagnostics)
        : source_(source), diagnostics_(diagnostics) {}

    bool run(const ParseNode& root, std::ostream& out) {
        const ParseNode* items = child(root, "ITEMS");
        std::vector<const ParseNode*> topItems;
        collectItems(items, topItems);
        if (topItems.size() != 1 || !startsWith(*topItems.front(), "shuru")) {
            error(root, "this code generation slice supports a main block without global declarations or functions");
            return false;
        }

        const ParseNode* statements = child(*topItems.front(), "STMTS");
        while (statements && !statements->children.empty() && statements->children.front()->symbol != "eps") {
            const ParseNode* statement = child(*statements, "STMT");
            if (statement && !lowerStatement(*statement)) return false;
            statements = child(*statements, "STMTS");
        }

        out << "# CITU three-address code v1\n# source: " << source_
            << "\n# instruction\tindex\topcode\targ1\targ2\tresult\n";
        for (size_t i = 0; i < code_.size(); ++i)
            out << "instruction\t" << i + 1 << '\t' << code_[i].op << '\t'
                << code_[i].a << '\t' << code_[i].b << '\t' << code_[i].result << '\n';
        return static_cast<bool>(out);
    }

private:
    struct Instruction { std::string op, a, b, result; };
    std::string source_;
    DiagnosticList& diagnostics_;
    std::set<std::string> variables_;
    std::vector<Instruction> code_;
    size_t nextTemp_ = 1;
    bool failed_ = false;

    void error(const ParseNode& node, const std::string& message) {
        if (failed_) return;
        failed_ = true;
        diagnostics_.error("codegen", node.line, node.col, message);
    }

    static void collectItems(const ParseNode* list, std::vector<const ParseNode*>& result) {
        if (!list) return;
        if (const ParseNode* item = child(*list, "ITEM")) result.push_back(item);
        collectItems(child(*list, "ITEMS"), result);
    }

    std::string temporary() { return "$t" + std::to_string(nextTemp_++); }
    std::string emit(const std::string& op, const std::string& a,
                     const std::string& b = "-", const std::string& result = "") {
        const std::string target = result.empty() ? temporary() : result;
        code_.push_back({op, a, b, target});
        return target;
    }

    bool lowerStatement(const ParseNode& statement) {
        if (const ParseNode* type = child(statement, "PTYPE")) {
            const std::string declared = type->children.empty() ? "" : type->children.front()->lexeme;
            const ParseNode* name = child(statement, "id");
            if (declared != "int" || !name) {
                error(statement, "initial code generation supports only int local variables");
                return false;
            }
            if (!variables_.insert(name->lexeme).second) {
                error(*name, "code generation subset does not support shadowed variable names");
                return false;
            }
            const ParseNode* rest = child(statement, "DECL_REST");
            if (!rest || startsWith(*rest, "[")) {
                if (rest && startsWith(*rest, "[")) error(*rest, "array declarations are not supported by this code generation slice");
                return !failed_;
            }
            const ParseNode* value = child(*rest, "EXPR");
            if (!value) return true;
            std::string source;
            if (!lowerExpression(*value, source)) return false;
            emit("move", source, "-", name->lexeme);
            return true;
        }

        const ParseNode* name = child(statement, "id");
        const ParseNode* idStatement = child(statement, "ID_STMT");
        if (!name || !idStatement) {
            error(statement, "only int declarations and simple assignments are supported by this code generation slice");
            return false;
        }
        if (!variables_.count(name->lexeme)) {
            error(*name, "assignment target is not a supported local int variable");
            return false;
        }
        const ParseNode* suffix = child(*idStatement, "SUFFIX");
        if (suffix && !suffix->children.empty() && suffix->children.front()->symbol != "eps") {
            error(*suffix, "array and struct assignments are not supported by this code generation slice");
            return false;
        }
        const ParseNode* value = child(*idStatement, "EXPR");
        if (!value) {
            error(*idStatement, "function calls are not supported by this code generation slice");
            return false;
        }
        std::string source;
        if (!lowerExpression(*value, source)) return false;
        emit("move", source, "-", name->lexeme);
        return true;
    }

    bool lowerExpression(const ParseNode& expression, std::string& value) {
        const ParseNode* orExpr = child(expression, "OR_EXPR");
        const ParseNode* andExpr = orExpr ? child(*orExpr, "AND_EXPR") : nullptr;
        const ParseNode* notExpr = andExpr ? child(*andExpr, "NOT_EXPR") : nullptr;
        const ParseNode* rel = notExpr ? child(*notExpr, "REL_EXPR") : nullptr;
        const ParseNode* tail = rel ? child(*rel, "REL_TAIL") : nullptr;
        if (!rel || (tail && !tail->children.empty() && tail->children.front()->symbol != "eps") ||
            (orExpr && !child(*orExpr, "OR_TAIL")->children.empty() && child(*orExpr, "OR_TAIL")->children.front()->symbol != "eps") ||
            (andExpr && !child(*andExpr, "AND_TAIL")->children.empty() && child(*andExpr, "AND_TAIL")->children.front()->symbol != "eps") ||
            startsWith(*notExpr, "nahi")) {
            error(expression, "code generation supports arithmetic expressions only");
            return false;
        }
        const ParseNode* arithmetic = child(*rel, "ARITH");
        return arithmetic && lowerArithmetic(*arithmetic, value);
    }

    bool lowerArithmetic(const ParseNode& node, std::string& value) {
        const ParseNode* term = child(node, "TERM");
        if (!term || !lowerTerm(*term, value)) return false;
        const ParseNode* tail = child(node, "ARITH_TAIL");
        while (tail && !tail->children.empty() && tail->children.front()->symbol != "eps") {
            const std::string op = tail->children.front()->lexeme;
            const std::string opcode = op == "+" ? "add" : op == "-" ? "sub" : "";
            if (opcode.empty()) {
                error(*tail->children.front(), "unsupported additive operator '" + op + "'");
                return false;
            }
            const ParseNode* right = child(*tail, "TERM");
            std::string rhs;
            if (!right || !lowerTerm(*right, rhs)) return false;
            value = emit(opcode, value, rhs);
            tail = child(*tail, "ARITH_TAIL");
        }
        return true;
    }

    bool lowerTerm(const ParseNode& node, std::string& value) {
        const ParseNode* unary = child(node, "UNARY");
        if (!unary || !lowerUnary(*unary, value)) return false;
        const ParseNode* tail = child(node, "TERM_TAIL");
        while (tail && !tail->children.empty() && tail->children.front()->symbol != "eps") {
            const std::string op = tail->children.front()->lexeme;
            const std::string opcode = op == "*" ? "mul" : op == "/" ? "div" : op == "%" ? "mod" : "";
            if (opcode.empty()) {
                error(*tail->children.front(), "unsupported multiplicative operator '" + op + "'");
                return false;
            }
            const ParseNode* right = child(*tail, "UNARY");
            std::string rhs;
            if (!right || !lowerUnary(*right, rhs)) return false;
            value = emit(opcode, value, rhs);
            tail = child(*tail, "TERM_TAIL");
        }
        return true;
    }

    bool lowerUnary(const ParseNode& node, std::string& value) {
        if (!node.children.empty() && node.children.front()->lexeme == "-") {
            const ParseNode* nested = child(node, "UNARY");
            std::string operand;
            if (!nested || !lowerUnary(*nested, operand)) return false;
            value = emit("neg", operand);
            return true;
        }
        const ParseNode* primary = child(node, "PRIMARY");
        return primary && lowerPrimary(*primary, value);
    }

    bool lowerPrimary(const ParseNode& node, std::string& value) {
        if (const ParseNode* literal = child(node, "intlit")) {
            value = literal->lexeme;
            return true;
        }
        if (const ParseNode* name = child(node, "id")) {
            if (!variables_.count(name->lexeme)) {
                error(*name, "identifier is not a supported local int variable");
                return false;
            }
            const ParseNode* idExpr = child(node, "ID_EXPR");
            const ParseNode* suffix = idExpr ? child(*idExpr, "SUFFIX") : nullptr;
            if (!suffix || (!suffix->children.empty() && suffix->children.front()->symbol != "eps")) {
                error(*name, "calls, arrays, and struct fields are not supported in this code generation slice");
                return false;
            }
            value = name->lexeme;
            return true;
        }
        if (const ParseNode* nested = child(node, "EXPR")) return lowerExpression(*nested, value);
        error(node, "unsupported arithmetic primary expression");
        return false;
    }
};

} // namespace

bool CodeGenerator::writeTAC(const ParseNode& root, const std::string& sourceName,
                             std::ostream& out, DiagnosticList& diagnostics) {
    Generator generator(sourceName, diagnostics);
    return generator.run(root, out);
}

} // namespace citu
