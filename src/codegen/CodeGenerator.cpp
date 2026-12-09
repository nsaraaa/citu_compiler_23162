#include "codegen/CodeGenerator.h"

#include <ostream>
#include <sstream>
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <utility>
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

        propagateConstants();
        removeUnreachableInstructions();
        fuseMultiplyAdd();
        return emitAssembly(out);
    }

private:
    struct Instruction {
        std::string op, a, b, result, extra;
        Instruction(std::string opcode, std::string argA = "-", std::string argB = "-",
                    std::string output = "", std::string additional = "")
            : op(std::move(opcode)), a(std::move(argA)), b(std::move(argB)),
              result(std::move(output)), extra(std::move(additional)) {}
    };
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
    std::unordered_map<std::string, std::string> commonExpressions_;
    std::vector<std::pair<std::string, std::string>> loopTargets_;
    size_t nextTemp_ = 1;
    size_t nextLabel_ = 1;
    bool failed_ = false;

    static bool isInteger(const std::string& s) {
        if (s.empty()) return false;
        char* end = nullptr;
        std::strtoll(s.c_str(), &end, 10);
        return end && *end == '\0';
    }
    static std::string asmLabel(const std::string& s) { return "L_" + s.substr(1); }
    static void load(std::ostream& out, const std::string& s, const std::string& reg,
                     const std::unordered_map<std::string,int>& slots) {
        if (isInteger(s)) {
            unsigned n = static_cast<unsigned>(std::strtoll(s.c_str(), nullptr, 10));
            out << "    movz " << reg << ", #" << (n & 65535) << '\n';
            if (n >> 16) out << "    movk " << reg << ", #" << (n >> 16) << ", lsl #16\n";
        } else if (slots.count(s)) out << "    ldr " << reg << ", [x29, #-" << slots.at(s) << "]\n";
    }
    static void store(std::ostream& out, const std::string& s, const std::string& reg,
                      const std::unordered_map<std::string,int>& slots) {
        if (slots.count(s)) out << "    str " << reg << ", [x29, #-" << slots.at(s) << "]\n";
    }
    static bool parseInt32(const std::string& text, int32_t& value) {
        if (!isInteger(text)) return false;
        errno = 0;
        const long long parsed = std::strtoll(text.c_str(), nullptr, 10);
        if (errno == ERANGE || parsed < std::numeric_limits<int32_t>::min() ||
            parsed > std::numeric_limits<int32_t>::max()) return false;
        value = static_cast<int32_t>(parsed);
        return true;
    }
    static bool foldInstruction(const Instruction& ins, std::string& value) {
        std::string folded;
        if (foldArithmetic(ins.op, ins.a, ins.b, folded)) { value = folded; return true; }
        int32_t operand = 0;
        if (ins.op == "neg" && parseInt32(ins.a, operand) &&
            operand != std::numeric_limits<int32_t>::min()) {
            value = std::to_string(-operand);
            return true;
        }
        if (ins.op == "shl" && parseInt32(ins.a, operand)) {
            int32_t shift = 0;
            if (parseInt32(ins.b, shift) && shift >= 0 && shift <= 30) {
                const int64_t result = static_cast<int64_t>(operand) * (1LL << shift);
                if (result >= std::numeric_limits<int32_t>::min() &&
                    result <= std::numeric_limits<int32_t>::max()) {
                    value = std::to_string(result);
                    return true;
                }
            }
        }
        if (ins.op == "div_pow2" && parseInt32(ins.a, operand)) {
            int32_t shift = 0;
            if (parseInt32(ins.b, shift) && shift > 0 && shift <= 30) {
                value = std::to_string(operand / (1LL << shift));
                return true;
            }
        }
        return false;
    }
    void propagateConstants() {
        std::unordered_map<std::string, std::string> constants;
        std::vector<Instruction> rewritten;
        rewritten.reserve(code_.size());
        auto replaceUse = [&](std::string& value) {
            const auto found = constants.find(value);
            if (found != constants.end()) value = found->second;
        };
        for (Instruction ins : code_) {
            if (ins.op == "func" || ins.op == "label") constants.clear();
            if (ins.op == "move") {
                replaceUse(ins.a);
                if (isInteger(ins.a)) constants[ins.result] = ins.a;
                else constants.erase(ins.result);
                rewritten.push_back(std::move(ins));
            } else if (ins.op == "add" || ins.op == "sub" || ins.op == "mul" ||
                       ins.op == "div" || ins.op == "mod" || ins.op == "neg" ||
                       ins.op == "shl" || ins.op == "div_pow2") {
                replaceUse(ins.a);
                if (ins.op != "neg") replaceUse(ins.b);
                std::string folded;
                if (foldInstruction(ins, folded)) {
                    ins = {"move", folded, "-", ins.result};
                    constants[ins.result] = folded;
                } else constants.erase(ins.result);
                rewritten.push_back(std::move(ins));
            } else if (ins.op.rfind("if_", 0) == 0) {
                replaceUse(ins.a);
                replaceUse(ins.b);
                bool taken = false;
                if (evaluateBranch(ins.op, ins.a, ins.b, taken)) {
                    if (taken) rewritten.push_back({"goto", "-", "-", ins.result});
                } else rewritten.push_back(std::move(ins));
                constants.clear();
            } else if (ins.op == "param" || ins.op == "return") {
                replaceUse(ins.a);
                rewritten.push_back(std::move(ins));
                if (rewritten.back().op == "return") constants.clear();
            } else if (ins.op == "load_index" || ins.op == "load_field") {
                replaceUse(ins.a);
                if (ins.op == "load_index") replaceUse(ins.b);
                constants.erase(ins.result);
                rewritten.push_back(std::move(ins));
                constants.clear();
            } else if (ins.op == "store_index" || ins.op == "store_field") {
                replaceUse(ins.a);
                replaceUse(ins.b);
                if (ins.op == "store_index") replaceUse(ins.result);
                rewritten.push_back(std::move(ins));
                constants.clear();
            } else if (ins.op == "call") {
                constants.erase(ins.result);
                rewritten.push_back(std::move(ins));
                constants.clear();
            } else if (ins.op == "goto" || ins.op == "endfunc" ||
                       ins.op == "alloc_array" || ins.op == "alloc_struct" ||
                       ins.op == "param_in") {
                if (ins.op == "alloc_array" || ins.op == "alloc_struct" || ins.op == "param_in")
                    constants.erase(ins.result);
                rewritten.push_back(std::move(ins));
                if (rewritten.back().op != "alloc_array" && rewritten.back().op != "alloc_struct" &&
                    rewritten.back().op != "param_in") constants.clear();
            } else rewritten.push_back(std::move(ins));
        }
        code_.swap(rewritten);
    }
    void removeUnreachableInstructions() {
        std::vector<Instruction> reachable;
        reachable.reserve(code_.size());
        bool unreachable = false;
        for (const Instruction& ins : code_) {
            if (unreachable) {
                if (ins.op != "label" && ins.op != "endfunc") continue;
                unreachable = false;
            }
            reachable.push_back(ins);
            if (ins.op == "goto" || ins.op == "return") unreachable = true;
        }
        code_.swap(reachable);
    }
    void fuseMultiplyAdd() {
        auto useCount = [&](const std::string& temporaryName) {
            size_t uses = 0;
            for (const Instruction& ins : code_) {
                uses += ins.a == temporaryName;
                uses += ins.b == temporaryName;
                uses += ins.op == "store_index" && ins.result == temporaryName;
            }
            return uses;
        };
        std::vector<Instruction> fused;
        fused.reserve(code_.size());
        for (size_t i = 0; i < code_.size();) {
            if (i + 1 < code_.size() && code_[i].op == "mul" &&
                code_[i + 1].op == "add" && code_[i].result.rfind("$t", 0) == 0 &&
                useCount(code_[i].result) == 1) {
                const Instruction& product = code_[i];
                const Instruction& sum = code_[i + 1];
                const bool productIsLeft = sum.a == product.result;
                const bool productIsRight = sum.b == product.result;
                if (productIsLeft != productIsRight) {
                    const std::string addend = productIsLeft ? sum.b : sum.a;
                    fused.emplace_back("madd", product.a, product.b, sum.result, addend);
                    i += 2;
                    continue;
                }
            }
            fused.push_back(code_[i++]);
        }
        code_.swap(fused);
    }
    bool emitAssembly(std::ostream& out) {
        out << "// CITU compiler output: AArch64 assembly\n// source: " << source_
            << "\n.section __TEXT,__text,regular,pure_instructions\n";
        size_t begin = 0;
        while (begin < code_.size()) {
            if (code_[begin].op != "func") { ++begin; continue; }
            size_t end = begin + 1;
            while (end < code_.size() && code_[end].op != "endfunc") ++end;
            if (end == code_.size()) return false;
            const std::string name = code_[begin].a;
            std::unordered_map<std::string,int> slots;
            int frame = 0;
            auto reserve = [&](const std::string& n, int bytes = 4) {
                if (n.empty() || n == "-" || slots.count(n)) return;
                frame += std::max(4, (bytes + 3) & ~3);
                slots[n] = frame;
            };
            for (size_t i = begin + 1; i < end; ++i) {
                const Instruction& x = code_[i];
                if (x.op == "alloc_array" || x.op == "alloc_struct") {
                    int count = std::max(1, std::atoi(x.op == "alloc_array" ? x.a.c_str() : x.b.c_str()));
                    reserve(x.result, count * 4);
                }
            }
            auto var = [&](const std::string& n) { if (!n.empty() && n != "-" && !isInteger(n) && n.rfind("$L", 0) != 0 && n != name && !functions_.count(n)) reserve(n); };
            for (size_t i = begin + 1; i < end; ++i) {
                const Instruction& x = code_[i];
                if (x.op == "param_in") var(x.result);
                else if (x.op == "move") { var(x.a); var(x.result); }
                else if (x.op == "add" || x.op == "sub" || x.op == "mul" || x.op == "div" || x.op == "mod") { var(x.a); var(x.b); var(x.result); }
                else if (x.op == "madd") { var(x.a); var(x.b); var(x.extra); var(x.result); }
                else if (x.op == "div_pow2") { var(x.a); var(x.result); }
                else if (x.op == "shl") { var(x.a); var(x.result); }
                else if (x.op == "neg") { var(x.a); var(x.result); }
                else if (x.op.rfind("if_",0)==0) { var(x.a); var(x.b); }
                else if (x.op == "load_index") { var(x.a); var(x.b); var(x.result); }
                else if (x.op == "store_index") { var(x.a); var(x.b); var(x.result); }
                else if (x.op == "load_field") { var(x.a); var(x.result); }
                else if (x.op == "store_field") { var(x.a); var(x.b); }
                else if (x.op == "param" || x.op == "return") var(x.a);
                else if (x.op == "call") var(x.result);
            }
            frame = (frame + 15) & ~15;
            bool leafFunction = true;
            for (size_t i = begin + 1; i < end; ++i)
                if (code_[i].op == "call") { leafFunction = false; break; }
            const bool framelessLeaf = leafFunction && frame == 0;
            const std::string ep = "L_return_" + name;
            out << "\n.globl _" << name << "\n.p2align 2\n_" << name << ":\n";
            if (framelessLeaf) {
                // No calls and no stack slots: the function can return directly.
            } else if (leafFunction) {
                out << "    str x29, [sp, #-16]!\n    mov x29, sp\n";
            } else {
                out << "    stp x29, x30, [sp, #-16]!\n    mov x29, sp\n";
            }
            if (frame) out << "    sub sp, sp, #" << frame << '\n';
            int arg = 0;
            for (size_t i = begin + 1; i < end; ++i) {
                const Instruction& x = code_[i];
                if (x.op == "param_in") store(out,x.result,"w"+std::to_string(arg++),slots);
                else if (x.op == "move") { load(out,x.a,"w9",slots); store(out,x.result,"w9",slots); }
                else if (x.op == "add" || x.op == "sub" || x.op == "mul" || x.op == "div" || x.op == "mod") {
                    load(out,x.a,"w9",slots); load(out,x.b,"w10",slots);
                    if (x.op == "div") out << "    sdiv w11, w9, w10\n";
                    else if (x.op == "mod") out << "    sdiv w11, w9, w10\n    msub w11, w11, w10, w9\n";
                    else out << "    " << (x.op=="add"?"add":x.op=="sub"?"sub":"mul") << " w11, w9, w10\n";
                    store(out,x.result,"w11",slots);
                } else if (x.op == "shl") {
                    load(out,x.a,"w9",slots);
                    out << "    lsl w11, w9, #" << x.b << '\n';
                    store(out,x.result,"w11",slots);
                } else if (x.op == "madd") {
                    load(out,x.a,"w9",slots);
                    load(out,x.b,"w10",slots);
                    load(out,x.extra,"w12",slots);
                    out << "    madd w11, w9, w10, w12\n";
                    store(out,x.result,"w11",slots);
                } else if (x.op == "div_pow2") {
                    const unsigned shift = static_cast<unsigned>(std::atoi(x.b.c_str()));
                    const unsigned mask = (1U << shift) - 1U;
                    load(out,x.a,"w9",slots);
                    out << "    asr w10, w9, #31\n"
                        << "    and w10, w10, #" << mask << '\n'
                        << "    add w11, w9, w10\n"
                        << "    asr w11, w11, #" << shift << '\n';
                    store(out,x.result,"w11",slots);
                } else if (x.op == "neg") { load(out,x.a,"w9",slots); out << "    neg w11, w9\n"; store(out,x.result,"w11",slots); }
                else if (x.op == "label") out << asmLabel(x.result) << ":\n";
                else if (x.op == "goto") out << "    b " << asmLabel(x.result) << '\n';
                else if (x.op.rfind("if_",0)==0) {
                    int32_t left = 0, right = 0;
                    const bool isEquality = x.op == "if_eq" || x.op == "if_ne";
                    const bool leftIsZero = parseInt32(x.a, left) && left == 0;
                    const bool rightIsZero = parseInt32(x.b, right) && right == 0;
                    if (isEquality && (leftIsZero || rightIsZero)) {
                        const std::string& value = leftIsZero ? x.b : x.a;
                        load(out,value,"w9",slots);
                        out << "    " << (x.op == "if_eq" ? "cbz" : "cbnz")
                            << " w9, " << asmLabel(x.result) << '\n';
                    } else {
                        load(out,x.a,"w9",slots);
                        int32_t immediate = 0;
                        const bool immediateFits = parseInt32(x.b, immediate) && immediate >= 0 &&
                            (immediate <= 4095 || (immediate % 4096 == 0 && immediate / 4096 <= 4095));
                        if (immediateFits) out << "    cmp w9, #" << immediate << '\n';
                        else { load(out,x.b,"w10",slots); out << "    cmp w9, w10\n"; }
                        out << "    b." << x.op.substr(3) << ' ' << asmLabel(x.result) << '\n';
                    }
                } else if (x.op == "load_field") {
                    out << "    ldr w10, [x29, #-" << slots[x.a]-std::atoi(x.b.c_str())*4 << "]\n"; store(out,x.result,"w10",slots);
                } else if (x.op == "store_field") {
                    load(out,x.a,"w9",slots); out << "    str w9, [x29, #-" << slots[x.b]-std::atoi(x.result.c_str())*4 << "]\n";
                } else if (x.op == "load_index" || x.op == "store_index") {
                    std::string base=x.op=="load_index"?x.a:x.b, idx=x.op=="load_index"?x.b:x.result;
                    bool direct = false;
                    if (isInteger(idx)) {
                        errno = 0;
                        const long long element = std::strtoll(idx.c_str(), nullptr, 10);
                        if (errno != ERANGE && element >= std::numeric_limits<int32_t>::min() &&
                            element <= std::numeric_limits<int32_t>::max()) {
                            const long long offset = static_cast<long long>(slots[base]) - element * 4;
                            if (offset >= -256 && offset <= 4095 && offset % 4 == 0) {
                                const std::string address = "[x29, #" +
                                    std::string(offset >= 0 ? "-" : "") +
                                    std::to_string(offset >= 0 ? offset : -offset) + "]";
                                if (x.op=="load_index") {
                                    out << "    ldr w9, " << address << '\n';
                                    store(out,x.result,"w9",slots);
                                } else {
                                    load(out,x.a,"w9",slots);
                                    out << "    str w9, " << address << '\n';
                                }
                                direct = true;
                            }
                        }
                    }
                    if (!direct) {
                        load(out,idx,"w10",slots);
                        out << "    sub x11, x29, #" << slots[base] << "\n    add x11, x11, w10, sxtw #2\n";
                        if (x.op=="load_index") { out << "    ldr w9, [x11]\n"; store(out,x.result,"w9",slots); }
                        else { load(out,x.a,"w9",slots); out << "    str w9, [x11]\n"; }
                    }
                } else if (x.op == "param") load(out,x.a,"w"+std::to_string(arg++),slots);
                else if (x.op == "call") { out << "    bl _" << x.a << '\n'; if(x.result!="-") store(out,x.result,"w0",slots); arg=0; }
                else if (x.op == "return") { if(x.a!="-") load(out,x.a,"w0",slots); else out << "    mov w0, #0\n"; out << "    b " << ep << '\n'; }
            }
            out << ep << ":\n";
            if (framelessLeaf) out << "    ret\n";
            else if (leafFunction) out << "    mov sp, x29\n    ldr x29, [sp], #16\n    ret\n";
            else out << "    mov sp, x29\n    ldp x29, x30, [sp], #16\n    ret\n";
            begin=end+1;
        }
        return static_cast<bool>(out);
    }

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
        if (parameters.size() > 8) {
            error(function, "AArch64 code generation supports at most eight integer parameters");
            return false;
        }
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
    static bool foldArithmetic(const std::string& op, const std::string& a,
                               const std::string& b, std::string& folded) {
        if (!isInteger(a) || !isInteger(b)) return false;
        errno = 0;
        const long long left = std::strtoll(a.c_str(), nullptr, 10);
        if (errno == ERANGE) return false;
        errno = 0;
        const long long right = std::strtoll(b.c_str(), nullptr, 10);
        if (errno == ERANGE) return false;
        if (left < std::numeric_limits<int32_t>::min() || left > std::numeric_limits<int32_t>::max() ||
            right < std::numeric_limits<int32_t>::min() || right > std::numeric_limits<int32_t>::max())
            return false;

        long long value = 0;
        if (op == "add") value = left + right;
        else if (op == "sub") value = left - right;
        else if (op == "mul") value = left * right;
        else if (op == "div" || op == "mod") {
            if (right == 0 || (left == std::numeric_limits<int32_t>::min() && right == -1))
                return false;
            value = op == "div" ? left / right : left % right;
        } else return false;

        if (value < std::numeric_limits<int32_t>::min() ||
            value > std::numeric_limits<int32_t>::max()) return false;
        folded = std::to_string(value);
        return true;
    }

    static int powerOfTwoShift(const std::string& value) {
        if (!isInteger(value)) return -1;
        errno = 0;
        const long long factor = std::strtoll(value.c_str(), nullptr, 10);
        if (errno == ERANGE || factor < 2 || factor > (1LL << 30) ||
            (factor & (factor - 1)) != 0) return -1;
        int shift = 0;
        for (long long n = factor; n > 1; n >>= 1) ++shift;
        return shift;
    }

    static bool evaluateBranch(const std::string& op, const std::string& a,
                               const std::string& b, bool& taken) {
        if (!isInteger(a) || !isInteger(b) || op.rfind("if_", 0) != 0) return false;
        errno = 0;
        const long long left = std::strtoll(a.c_str(), nullptr, 10);
        if (errno == ERANGE) return false;
        errno = 0;
        const long long right = std::strtoll(b.c_str(), nullptr, 10);
        if (errno == ERANGE || left < std::numeric_limits<int32_t>::min() ||
            left > std::numeric_limits<int32_t>::max() ||
            right < std::numeric_limits<int32_t>::min() ||
            right > std::numeric_limits<int32_t>::max()) return false;
        if (op == "if_eq") taken = left == right;
        else if (op == "if_ne") taken = left != right;
        else if (op == "if_lt") taken = left < right;
        else if (op == "if_le") taken = left <= right;
        else if (op == "if_gt") taken = left > right;
        else if (op == "if_ge") taken = left >= right;
        else return false;
        return true;
    }

    std::string emit(const std::string& op, const std::string& a,
                     const std::string& b = "-", const std::string& result = "") {
        const bool isArithmetic = op == "add" || op == "sub" || op == "mul" ||
            op == "div" || op == "mod" || op == "shl" || op == "div_pow2" || op == "neg";
        if (!isArithmetic && !(op == "move" && a == result)) commonExpressions_.clear();
        if (op == "move" && a == result) return result;
        bool branchTaken = false;
        if (!result.empty() && evaluateBranch(op, a, b, branchTaken)) {
            if (branchTaken) code_.push_back({"goto", "-", "-", result});
            return result;
        }
        std::string folded;
        if (foldArithmetic(op, a, b, folded)) {
            if (result.empty()) return folded;
            code_.push_back({"move", folded, "-", result});
            return result;
        }
        if (result.empty()) {
            if ((op == "add" && b == "0") || (op == "sub" && b == "0") ||
                (op == "mul" && b == "1") || (op == "div" && b == "1")) return a;
            if ((op == "add" && a == "0") || (op == "mul" && a == "1")) return b;
            if (op == "mul" && (a == "0" || b == "0")) return "0";
            if (op == "mod" && b == "1") return "0";
        } else if (op == "mod" && b == "1") {
            code_.push_back({"move", "0", "-", result});
            return result;
        }
        const std::string target = result.empty() ? temporary() : result;
        std::string emittedOp = op, emittedA = a, emittedB = b;
        if (op == "mul") {
            int shift = powerOfTwoShift(a);
            if (shift >= 0) {
                emittedOp = "shl";
                emittedA = b;
                emittedB = std::to_string(shift);
            } else if ((shift = powerOfTwoShift(b)) >= 0) {
                emittedOp = "shl";
                emittedB = std::to_string(shift);
            }
        } else if (op == "div") {
            const int shift = powerOfTwoShift(b);
            if (shift > 0) {
                emittedOp = "div_pow2";
                emittedB = std::to_string(shift);
            }
        }
        const bool cacheable = result.empty() && isArithmetic;
        std::string expressionKey;
        if (cacheable) {
            if ((emittedOp == "add" || emittedOp == "mul") && emittedB < emittedA)
                std::swap(emittedA, emittedB);
            expressionKey = emittedOp + "|" + emittedA + "|" + emittedB;
            const auto existing = commonExpressions_.find(expressionKey);
            if (existing != commonExpressions_.end()) return existing->second;
        }
        // Small algebraic peephole: remove identity operations before assembly
        // emission so they do not become needless arithmetic instructions.
        if ((op == "add" && b == "0") || (op == "sub" && b == "0") ||
            (op == "mul" && b == "1") || (op == "div" && b == "1")) {
            code_.push_back({"move", a, "-", target});
        } else if ((op == "add" && a == "0") || (op == "mul" && a == "1")) {
            code_.push_back({"move", b, "-", target});
        } else if (op == "mul" && (a == "0" || b == "0")) {
            code_.push_back({"move", "0", "-", target});
        } else {
            code_.push_back({emittedOp, emittedA, emittedB, target});
        }
        if (cacheable) commonExpressions_[expressionKey] = target;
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
            if (rest && !startsWith(*rest, ";")) {
                error(*rest, "struct variable initializers are not supported by this code generation slice");
                return false;
            }
            if (!variables_.emplace(names.back()->lexeme, VariableInfo{tag, false}).second) {
                error(*names.back(), "code generation subset does not support shadowed variable names");
                return false;
            }
            emit("alloc_struct", tag, std::to_string(structs_[tag].fields.size()), names.back()->lexeme);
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
        if (expressions.size() > 8) {
            error(name, "AArch64 code generation supports at most eight integer arguments");
            return false;
        }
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

bool CodeGenerator::writeAssembly(const ParseNode& root, const std::string& sourceName,
                                  std::ostream& out, DiagnosticList& diagnostics) {
    Generator generator(sourceName, diagnostics);
    return generator.run(root, out);
}

} // namespace citu
