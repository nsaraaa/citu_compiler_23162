#include "codegen/CodeGenerator.h"

#include <ostream>
#include <unordered_map>
#include <vector>

namespace citu {
namespace {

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

bool startsWith(const ParseNode& node, const std::string& text) {
    return !node.children.empty() && node.children.front()->lexeme == text;
}

void collectArguments(const ParseNode& node, std::vector<const ParseNode*>& result) {
    if (const ParseNode* expression = child(node, "EXPR")) result.push_back(expression);
    if (const ParseNode* tail = child(node, "ARGS_TAIL")) collectArguments(*tail, result);
}

class Generator {
public:
    Generator(const std::string& source, DiagnosticList& diagnostics)
        : source_(source), diagnostics_(diagnostics) {}

    bool run(const ParseNode& root, std::ostream& out) {
        const ParseNode* items = child(root, "ITEMS");
        std::vector<const ParseNode*> topItems;
        collectItems(items, topItems);
        const ParseNode* main = nullptr;
        for (const ParseNode* item : topItems) {
            if (startsWith(*item, "shuru")) {
                if (main) { error(*item, "multiple main blocks in code generation input"); return false; }
                main = item;
            } else if (child(*item, "kaam")) {
                const ParseNode* name = child(*item, "id");
                if (!name || functions_.count(name->lexeme)) {
                    error(*item, "missing or duplicate function name");
                    return false;
                }
                functions_[name->lexeme] = describeFunction(*item);
            } else if (child(*item, "struct")) {
                if (!prepareStruct(*item)) return false;
            } else {
                error(*item, "global variables are not supported by this code generation slice");
                return false;
            }
        }
        if (!main) {
            error(root, "code generation input has no main block");
            return false;
        }

        for (const ParseNode* item : topItems) {
            if (child(*item, "kaam") && !lowerFunction(*item)) return false;
        }
        variables_.clear();
        loopTargets_.clear();
        emit("func", "main", "0", "-");
        if (const ParseNode* block = child(*main, "STMTS")) {
            if (!lowerStatements(*block)) return false;
        }
        emit("return", "0", "-", "-");
        emit("endfunc", "-", "-", "-");

        out << "# CITU three-address code v1\n# source: " << source_
            << "\n# instruction\tindex\topcode\targ1\targ2\tresult\n";
        for (size_t i = 0; i < code_.size(); ++i)
            out << "instruction\t" << i + 1 << '\t' << code_[i].op << '\t'
                << code_[i].a << '\t' << code_[i].b << '\t' << code_[i].result << '\n';
        return static_cast<bool>(out);
    }

private:
    struct Instruction { std::string op, a, b, result; };
    struct FunctionInfo { std::string returnType; std::vector<std::string> parameterTypes; };
    struct VariableInfo { std::string type; bool array = false; };
    struct StructInfo { std::unordered_map<std::string, size_t> fields; };
    struct Location { std::string kind, base, index, field; };
    std::string source_;
    DiagnosticList& diagnostics_;
    std::unordered_map<std::string, VariableInfo> variables_;
    std::vector<Instruction> code_;
    std::unordered_map<std::string, FunctionInfo> functions_;
    std::unordered_map<std::string, StructInfo> structs_;
    std::vector<std::pair<std::string, std::string>> loopTargets_;
    size_t nextTemp_ = 1;
    size_t nextLabel_ = 1;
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

    static void collectFields(const ParseNode* list, std::vector<const ParseNode*>& result) {
        if (!list) return;
        if (const ParseNode* field = child(*list, "FIELD")) result.push_back(field);
        collectFields(child(*list, "FIELDS"), result);
    }

    bool prepareStruct(const ParseNode& item) {
        const ParseNode* tag = child(item, "id");
        const ParseNode* definition = child(item, "STRUCT_ITEM");
        if (!tag || !definition || structs_.count(tag->lexeme)) {
            error(item, "missing or duplicate struct definition");
            return false;
        }
        std::vector<const ParseNode*> fields;
        collectFields(child(*definition, "FIELDS"), fields);
        StructInfo info;
        for (size_t i = 0; i < fields.size(); ++i) {
            const ParseNode* type = child(*fields[i], "PTYPE");
            const ParseNode* name = child(*fields[i], "id");
            const ParseNode* rest = child(*fields[i], "FIELD_REST");
            if (!type || type->children.empty() || type->children.front()->lexeme != "int" ||
                !name || (rest && startsWith(*rest, "["))) {
                error(*fields[i], "struct fields must be scalar int members in this code generation slice");
                return false;
            }
            if (!info.fields.emplace(name->lexeme, i).second) {
                error(*name, "duplicate struct field");
                return false;
            }
        }
        structs_.emplace(tag->lexeme, std::move(info));
        return true;
    }

    static void collectParameters(const ParseNode& list, std::vector<const ParseNode*>& result) {
        if (const ParseNode* parameter = child(list, "PARAM")) result.push_back(parameter);
        if (const ParseNode* tail = child(list, "PARAMS_TAIL")) collectParameters(*tail, result);
    }

    static FunctionInfo describeFunction(const ParseNode& function) {
        FunctionInfo info;
        const ParseNode* returnType = child(function, "RTYPE");
        const ParseNode* primitive = returnType ? child(*returnType, "PTYPE") : nullptr;
        const ParseNode* voidType = returnType ? child(*returnType, "void") : nullptr;
        if (primitive && !primitive->children.empty()) info.returnType = primitive->children.front()->lexeme;
        else if (voidType) info.returnType = "void";
        if (const ParseNode* parameters = child(function, "PARAMS")) {
            std::vector<const ParseNode*> list;
            collectParameters(*parameters, list);
            for (const ParseNode* parameter : list) {
                const ParseNode* type = child(*parameter, "PTYPE");
                info.parameterTypes.push_back(type && !type->children.empty()
                    ? type->children.front()->lexeme : "struct");
            }
        }
        return info;
    }

    bool lowerFunction(const ParseNode& function) {
        const ParseNode* name = child(function, "id");
        const ParseNode* body = child(function, "BLOCK");
        const FunctionInfo info = name ? functions_.at(name->lexeme) : FunctionInfo{};
        if (!name || !body || (info.returnType != "int" && info.returnType != "void")) {
            error(function, "initial function code generation supports int or void return types");
            return false;
        }
        std::vector<const ParseNode*> parameters;
        if (const ParseNode* list = child(function, "PARAMS")) collectParameters(*list, parameters);
        variables_.clear();
        loopTargets_.clear();
        emit("func", name->lexeme, std::to_string(parameters.size()), "-");
        for (size_t i = 0; i < parameters.size(); ++i) {
            const ParseNode* type = child(*parameters[i], "PTYPE");
            const ParseNode* parameterName = child(*parameters[i], "id");
            if (!type || type->children.empty() || type->children.front()->lexeme != "int" || !parameterName) {
                error(*parameters[i], "function parameters must have type int in this code generation slice");
                return false;
            }
            if (!variables_.emplace(parameterName->lexeme, VariableInfo{"int", false}).second) {
                error(*parameterName, "duplicate parameter name");
                return false;
            }
            emit("param_in", std::to_string(i), "-", parameterName->lexeme);
        }
        if (!lowerBlock(*body)) return false;
        if (info.returnType == "void") emit("return", "-", "-", "-");
        emit("endfunc", "-", "-", "-");
        return true;
    }

    bool lowerStatements(const ParseNode& list) {
        const ParseNode* statements = &list;
        while (!statements->children.empty() && statements->children.front()->symbol != "eps") {
            const ParseNode* statement = child(*statements, "STMT");
            if (!statement || !lowerStatement(*statement)) return false;
            statements = child(*statements, "STMTS");
            if (!statements) break;
        }
        return true;
    }

    std::string temporary() { return "$t" + std::to_string(nextTemp_++); }
    std::string emit(const std::string& op, const std::string& a,
                     const std::string& b = "-", const std::string& result = "") {
        const std::string target = result.empty() ? temporary() : result;
        code_.push_back({op, a, b, target});
        return target;
    }

    bool lowerStatement(const ParseNode& statement) {
        if (startsWith(statement, "agar")) return lowerIf(statement);
        if (startsWith(statement, "jabtak")) return lowerWhile(statement);
        if (startsWith(statement, "liye")) return lowerFor(statement);
        if (startsWith(statement, "nikalo") || startsWith(statement, "jari")) {
            if (loopTargets_.empty()) {
                error(statement, "loop control statement used outside a loop");
                return false;
            }
            emit("goto", "-", "-", startsWith(statement, "nikalo")
                ? loopTargets_.back().first : loopTargets_.back().second);
            return true;
        }
        if (startsWith(statement, "wapas")) {
            const ParseNode* value = child(statement, "RET_VAL");
            const ParseNode* expression = value ? child(*value, "EXPR") : nullptr;
            std::string result = "-";
            if (expression && !lowerExpression(*expression, result)) return false;
            emit("return", result, "-", "-");
            return true;
        }
        if (const ParseNode* block = child(statement, "BLOCK")) return lowerBlock(*block);
        if (child(statement, "struct")) {
            const auto names = children(statement, "id");
            if (names.size() < 2 || !structs_.count(names.front()->lexeme)) {
                error(statement, "unknown or malformed struct variable declaration");
                return false;
            }
            const std::string& tag = names.front()->lexeme;
            const ParseNode* rest = child(statement, "DECL_REST");
            if (rest && !isEmpty(rest)) {
                error(*rest, "struct variable initializers are not supported by this code generation slice");
                return false;
            }
            if (!variables_.emplace(names.back()->lexeme, VariableInfo{tag, false}).second) {
                error(*names.back(), "code generation subset does not support shadowed variable names");
                return false;
            }
            emit("alloc_struct", tag, "-", names.back()->lexeme);
            return true;
        }
        if (const ParseNode* type = child(statement, "PTYPE")) {
            const std::string declared = type->children.empty() ? "" : type->children.front()->lexeme;
            const ParseNode* name = child(statement, "id");
            if (declared != "int" || !name) {
                error(statement, "initial code generation supports only int local variables");
                return false;
            }
            if (variables_.count(name->lexeme)) {
                error(*name, "code generation subset does not support shadowed variable names");
                return false;
            }
            const ParseNode* rest = child(statement, "DECL_REST");
            if (rest && startsWith(*rest, "[")) {
                const ParseNode* size = child(*rest, "intlit");
                if (!size || size->lexeme.empty() || size->lexeme.find_first_not_of('0') == std::string::npos) {
                    error(*rest, "array size must be positive");
                    return false;
                }
                variables_.emplace(name->lexeme, VariableInfo{"int", true});
                emit("alloc_array", size->lexeme, "-", name->lexeme);
                return true;
            }
            variables_.emplace(name->lexeme, VariableInfo{"int", false});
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
        if (startsWith(*idStatement, "(")) {
            std::string ignored;
            return lowerCall(*name, child(*idStatement, "ARGS"), false, ignored);
        }
        const ParseNode* value = child(*idStatement, "EXPR");
        if (!value) {
            error(*idStatement, "unsupported identifier statement");
            return false;
        }
        return lowerAssignment(*name, child(*idStatement, "SUFFIX"), *value);
    }

    bool lowerAssignment(const ParseNode& name, const ParseNode* suffix, const ParseNode& expression) {
        Location location;
        if (!resolveLocation(name, suffix, location)) return false;
        std::string source;
        if (!lowerExpression(expression, source)) return false;
        if (location.kind == "scalar") emit("move", source, "-", name.lexeme);
        else if (location.kind == "array") emit("store_index", source, location.base, location.index);
        else emit("store_field", source, location.base, location.field);
        return true;
    }

    bool resolveLocation(const ParseNode& name, const ParseNode* suffix, Location& location) {
        auto variable = variables_.find(name.lexeme);
        if (variable == variables_.end()) {
            error(name, "identifier is not a supported local variable");
            return false;
        }
        location.base = name.lexeme;
        if (!suffix || isEmpty(suffix)) {
            if (variable->second.array || structs_.count(variable->second.type)) {
                error(name, "aggregate value needs an array index or struct field");
                return false;
            }
            location.kind = "scalar";
            return true;
        }
        if (startsWith(*suffix, "[")) {
            if (!variable->second.array || !isEmpty(child(*suffix, "SUFFIX"))) {
                error(*suffix, "only one index into a local int array is supported");
                return false;
            }
            const ParseNode* index = child(*suffix, "EXPR");
            if (!index || !lowerExpression(*index, location.index)) return false;
            location.kind = "array";
            return true;
        }
        if (startsWith(*suffix, ".")) {
            const auto structure = structs_.find(variable->second.type);
            const ParseNode* field = child(*suffix, "id");
            if (structure == structs_.end() || !field || !isEmpty(child(*suffix, "SUFFIX"))) {
                error(*suffix, "only one int field access on a local struct is supported");
                return false;
            }
            const auto member = structure->second.fields.find(field->lexeme);
            if (member == structure->second.fields.end()) {
                error(*field, "unknown struct field '" + field->lexeme + "'");
                return false;
            }
            location.kind = "field";
            location.field = std::to_string(member->second);
            return true;
        }
        error(*suffix, "unsupported aggregate access");
        return false;
    }

    bool lowerForInit(const ParseNode& init) {
        if (init.children.empty() || init.children.front()->symbol == "eps") return true;
        const ParseNode* name = child(init, "id");
        const ParseNode* expression = child(init, "EXPR");
        if (!name || !expression) {
            error(init, "for-loop initializer must declare or assign an int variable");
            return false;
        }
        if (const ParseNode* type = child(init, "PTYPE")) {
            if (type->children.empty() || type->children.front()->lexeme != "int") {
                error(*type, "for-loop variables must have type int in this code generation slice");
                return false;
            }
            if (!variables_.emplace(name->lexeme, VariableInfo{"int", false}).second) {
                error(*name, "code generation subset does not support shadowed variable names");
                return false;
            }
            std::string value;
            if (!lowerExpression(*expression, value)) return false;
            emit("move", value, "-", name->lexeme);
            return true;
        }
        return lowerAssignment(*name, child(init, "SUFFIX"), *expression);
    }

    bool lowerForUpdate(const ParseNode& update) {
        if (update.children.empty() || update.children.front()->symbol == "eps") return true;
        const ParseNode* name = child(update, "id");
        const ParseNode* expression = child(update, "EXPR");
        if (!name || !expression) {
            error(update, "for-loop update must assign an int variable");
            return false;
        }
        return lowerAssignment(*name, child(update, "SUFFIX"), *expression);
    }

    bool lowerWhile(const ParseNode& statement) {
        const ParseNode* condition = child(statement, "EXPR");
        const ParseNode* body = child(statement, "BLOCK");
        if (!condition || !body) {
            error(statement, "malformed jabtak loop in typed input");
            return false;
        }
        const std::string start = newLabel(), exit = newLabel();
        emit("label", "-", "-", start);
        if (!lowerCondition(*condition, exit)) return false;
        loopTargets_.push_back({exit, start});
        const bool bodyOk = lowerBlock(*body);
        loopTargets_.pop_back();
        if (!bodyOk) return false;
        emit("goto", "-", "-", start);
        emit("label", "-", "-", exit);
        return true;
    }

    bool lowerFor(const ParseNode& statement) {
        const ParseNode* init = child(statement, "FOR_INIT");
        const ParseNode* optionalCondition = child(statement, "EXPR_OPT");
        const ParseNode* update = child(statement, "FOR_UPDATE");
        const ParseNode* body = child(statement, "BLOCK");
        if (!init || !optionalCondition || !update || !body) {
            error(statement, "malformed liye loop in typed input");
            return false;
        }
        if (!lowerForInit(*init)) return false;
        const std::string start = newLabel(), updateLabel = newLabel(), exit = newLabel();
        emit("label", "-", "-", start);
        if (const ParseNode* condition = child(*optionalCondition, "EXPR"))
            if (!lowerCondition(*condition, exit)) return false;
        loopTargets_.push_back({exit, updateLabel});
        const bool bodyOk = lowerBlock(*body);
        loopTargets_.pop_back();
        if (!bodyOk) return false;
        emit("label", "-", "-", updateLabel);
        if (!lowerForUpdate(*update)) return false;
        emit("goto", "-", "-", start);
        emit("label", "-", "-", exit);
        return true;
    }

    bool lowerExpression(const ParseNode& expression, std::string& value) {
        const ParseNode* orExpr = child(expression, "OR_EXPR");
        const ParseNode* andExpr = orExpr ? child(*orExpr, "AND_EXPR") : nullptr;
        const ParseNode* notExpr = andExpr ? child(*andExpr, "NOT_EXPR") : nullptr;
        const ParseNode* rel = notExpr ? child(*notExpr, "REL_EXPR") : nullptr;
        if (!orExpr || !andExpr || !notExpr || !rel ||
            !isEmpty(child(*orExpr, "OR_TAIL")) || !isEmpty(child(*andExpr, "AND_TAIL")) ||
            !isEmpty(child(*rel, "REL_TAIL")) || startsWith(*notExpr, "nahi")) {
            error(expression, "code generation supports arithmetic expressions only");
            return false;
        }
        const ParseNode* arithmetic = child(*rel, "ARITH");
        return arithmetic && lowerArithmetic(*arithmetic, value);
    }

    static bool isEmpty(const ParseNode* node) {
        return node && !node->children.empty() && node->children.front()->symbol == "eps";
    }

    std::string newLabel() { return "$L" + std::to_string(nextLabel_++); }

    bool lowerCondition(const ParseNode& expression, const std::string& falseLabel) {
        const ParseNode* orExpr = child(expression, "OR_EXPR");
        const ParseNode* andExpr = orExpr ? child(*orExpr, "AND_EXPR") : nullptr;
        const ParseNode* notExpr = andExpr ? child(*andExpr, "NOT_EXPR") : nullptr;
        const ParseNode* rel = notExpr ? child(*notExpr, "REL_EXPR") : nullptr;
        const ParseNode* tail = rel ? child(*rel, "REL_TAIL") : nullptr;
        const ParseNode* opNode = tail ? child(*tail, "REL_OP") : nullptr;
        const ParseNode* right = tail ? child(*tail, "ARITH") : nullptr;
        if (!orExpr || !andExpr || !notExpr || !rel || !tail || isEmpty(tail) ||
            !isEmpty(child(*orExpr, "OR_TAIL")) || !isEmpty(child(*andExpr, "AND_TAIL")) ||
            startsWith(*notExpr, "nahi") || !opNode || opNode->children.empty() || !right) {
            error(expression, "agar code generation currently requires one relational comparison");
            return false;
        }

        std::string leftValue, rightValue;
        const ParseNode* left = child(*rel, "ARITH");
        if (!left || !lowerArithmetic(*left, leftValue) || !lowerArithmetic(*right, rightValue)) return false;
        const std::string op = opNode->children.front()->lexeme;
        std::string branch;
        if (op == "==") branch = "if_ne";
        else if (op == "!=") branch = "if_eq";
        else if (op == "<") branch = "if_ge";
        else if (op == "<=") branch = "if_gt";
        else if (op == ">") branch = "if_le";
        else if (op == ">=") branch = "if_lt";
        else {
            error(*opNode->children.front(), "unsupported comparison operator '" + op + "'");
            return false;
        }
        emit(branch, leftValue, rightValue, falseLabel);
        return true;
    }

    bool lowerBlock(const ParseNode& block) {
        const ParseNode* statements = child(block, "STMTS");
        while (statements && !statements->children.empty() && statements->children.front()->symbol != "eps") {
            const ParseNode* statement = child(*statements, "STMT");
            if (statement && !lowerStatement(*statement)) return false;
            statements = child(*statements, "STMTS");
        }
        return true;
    }

    bool lowerElseBody(const ParseNode& body) {
        if (startsWith(body, "agar")) return lowerIf(body);
        if (const ParseNode* block = child(body, "BLOCK")) return lowerBlock(*block);
        error(body, "unsupported else branch");
        return false;
    }

    bool lowerIf(const ParseNode& statement) {
        const ParseNode* condition = child(statement, "EXPR");
        const ParseNode* body = child(statement, "BLOCK");
        const ParseNode* alternative = child(statement, "ELSE_PART");
        if (!condition || !body || !alternative) {
            error(statement, "malformed agar statement in typed input");
            return false;
        }
        const bool hasElse = !isEmpty(alternative);
        const std::string falseLabel = newLabel();
        const std::string endLabel = hasElse ? newLabel() : falseLabel;
        if (!lowerCondition(*condition, falseLabel) || !lowerBlock(*body)) return false;
        if (hasElse) emit("goto", "-", "-", endLabel);
        emit("label", "-", "-", falseLabel);
        if (hasElse) {
            const ParseNode* elseBody = child(*alternative, "ELSE_BODY");
            if (!elseBody || !lowerElseBody(*elseBody)) return false;
            emit("label", "-", "-", endLabel);
        }
        return true;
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

    bool lowerCall(const ParseNode& name, const ParseNode* arguments,
                   bool valueRequired, std::string& result) {
        const auto function = functions_.find(name.lexeme);
        if (function == functions_.end()) {
            error(name, "call to undeclared function '" + name.lexeme + "'");
            return false;
        }
        std::vector<const ParseNode*> expressions;
        if (arguments) collectArguments(*arguments, expressions);
        if (expressions.size() != function->second.parameterTypes.size()) {
            error(name, "function '" + name.lexeme + "' called with the wrong number of arguments");
            return false;
        }
        if (valueRequired && function->second.returnType == "void") {
            error(name, "void function call cannot be used as an expression");
            return false;
        }
        std::vector<std::string> values;
        for (const ParseNode* expression : expressions) {
            std::string argument;
            if (!lowerExpression(*expression, argument)) return false;
            values.push_back(argument);
        }
        for (const std::string& argument : values) emit("param", argument, "-", "-");
        result = valueRequired ? temporary() : "-";
        emit("call", name.lexeme, std::to_string(values.size()), result);
        return true;
    }

    bool lowerPrimary(const ParseNode& node, std::string& value) {
        if (const ParseNode* literal = child(node, "intlit")) {
            value = literal->lexeme;
            return true;
        }
        if (const ParseNode* name = child(node, "id")) {
            const ParseNode* idExpr = child(node, "ID_EXPR");
            if (idExpr && startsWith(*idExpr, "("))
                return lowerCall(*name, child(*idExpr, "ARGS"), true, value);
            const ParseNode* suffix = idExpr ? child(*idExpr, "SUFFIX") : nullptr;
            Location location;
            if (!resolveLocation(*name, suffix, location)) return false;
            if (location.kind == "scalar") value = name->lexeme;
            else if (location.kind == "array") value = emit("load_index", location.base, location.index);
            else value = emit("load_field", location.base, location.field);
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
