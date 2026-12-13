#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <cerrno>
#include <cstring>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/Diagnostics.h"
#include "common/FileUtil.h"
#include "common/ParseTreeFile.h"
#include "common/TokenFile.h"
#include "lexer/Lexer.h"
#include "parser/Grammar.h"
#include "parser/Parser.h"
#include "codegen/CodeGenerator.h"
#include "semantic/SemanticAnalyzer.h"

using namespace citu;

extern char** environ;

namespace {

const char* kDefaultGrammar = "docs/grammar/citu.grammar.txt";

const char* kUsage =
    "CITU Compiler - lexer, parser, semantic analysis, and AArch64 code generation\n\n"
    "Usage:\n"
    "  citu lex     <program.citu>  [-o tokens_file]\n"
    "  citu parse   <tokens_file>   [-o parse_file] [--trace trace_file] [--grammar file]\n"
    "  citu semantic <parse_file>   [-o symbols_file] [--typed-out typed_file]\n"
    "  citu codegen  <typed_file>   [-o assembly_file]\n"
    "  citu assemble <assembly_file> [-o object_file]\n"
    "  citu link     <object_file>... [-o executable]\n"
    "  citu build    <program.citu> [--out-dir dir] [-o executable] [--trace] [--grammar file]\n"
    "  citu front   <program.citu>  [--out-dir dir] [--trace] [--grammar file]\n"
    "  citu grammar [-o report_file] [--grammar file]\n\n"
    "Defaults: grammar = docs/grammar/citu.grammar.txt\n"
    "          intermediates = build/<name>.tokens, build/<name>.parse, build/<name>.symbols\n";

std::string outPath(const std::string& dir, const std::string& stem, const std::string& ext) {
    return (std::filesystem::path(dir) / (stem + ext)).string();
}

bool loadGrammar(const std::string& path, Grammar& g) {
    std::string err;
    if (!Grammar::load(path, g, err)) { std::cerr << "error: " << err << "\n"; return false; }
    if (!g.conflicts().empty()) {
        std::cerr << "error: grammar '" << path << "' is not LL(1):\n";
        for (const auto& c : g.conflicts()) std::cerr << "  " << c << "\n";
        return false;
    }
    return true;
}

int runLex(const std::string& input, const std::string& out) {
    std::string src;
    if (!readFile(input, src)) { std::cerr << "error: cannot open '" << input << "'\n"; return 1; }
    DiagnosticList diag(input);
    Lexer lexer(src, diag);
    std::vector<Token> tokens = lexer.tokenize();
    if (diag.hasErrors()) {
        diag.print(std::cerr);
        std::cerr << "Lexing failed: " << diag.count() << " error(s).\n";
        return 1;
    }
    if (!TokenFile::write(out, tokens, input)) { std::cerr << "error: cannot write '" << out << "'\n"; return 1; }
    std::cout << "[lexer]  OK  " << tokens.size() - 1 << " tokens -> " << out << "\n";
    return 0;
}

int runParse(const std::string& tokensPath, const std::string& out,
             const std::string& tracePath, const std::string& grammarPath) {
    std::vector<Token> tokens;
    std::string sourceName, err;
    if (!TokenFile::read(tokensPath, tokens, sourceName, err)) { std::cerr << "error: " << err << "\n"; return 1; }

    Grammar grammar;
    if (!loadGrammar(grammarPath, grammar)) return 3;

    DiagnosticList diag(sourceName);
    Parser parser(grammar, diag);
    std::ofstream traceFile;
    if (!tracePath.empty()) {
        makeParentDirs(tracePath);
        traceFile.open(tracePath);
        traceFile << "step\taction\tdetail\n";
    }
    auto tree = parser.parse(tokens, tracePath.empty() ? nullptr : &traceFile);
    if (!tree) {
        diag.print(std::cerr);
        std::cerr << "Parsing failed: " << diag.count() << " error(s).\n";
        return 1;
    }
    makeParentDirs(out);
    std::ofstream f(out);
    if (!f) { std::cerr << "error: cannot write '" << out << "'\n"; return 1; }
    f << "# CITU parse tree\n# source: " << sourceName << "\n";
    Parser::dumpTree(f, *tree);
    std::cout << "[parser] OK  " << parser.productionsApplied() << " productions -> " << out << "\n";
    if (!tracePath.empty()) std::cout << "[parser] trace -> " << tracePath << "\n";
    return 0;
}

int runSemantic(const std::string& parsePath, const std::string& out, const std::string& typedOut) {
    std::unique_ptr<ParseNode> tree;
    std::string sourceName, err;
    if (!readParseTree(parsePath, tree, sourceName, err)) {
        std::cerr << "error: " << err << "\n";
        return 1;
    }

    std::ostringstream symbols;
    std::ostringstream typed;
    DiagnosticList diag(sourceName);
    if (!SemanticAnalyzer::writeArtifacts(*tree, sourceName, symbols, typed, diag)) {
        diag.print(std::cerr);
        std::cerr << "Semantic analysis failed: " << diag.count() << " error(s).\n";
        return 1;
    }

    makeParentDirs(out);
    std::ofstream file(out);
    if (!file) { std::cerr << "error: cannot write '" << out << "'\n"; return 1; }
    file << symbols.str();
    if (!file) { std::cerr << "error: failed writing '" << out << "'\n"; return 1; }
    makeParentDirs(typedOut);
    std::ofstream typedFile(typedOut);
    if (!typedFile) { std::cerr << "error: cannot write '" << typedOut << "'\n"; return 1; }
    typedFile << typed.str();
    if (!typedFile) { std::cerr << "error: failed writing '" << typedOut << "'\n"; return 1; }
    std::cout << "[semantic] OK  symbols -> " << out << "\n[semantic] typed AST -> " << typedOut << "\n";
    return 0;
}

int runCodegen(const std::string& typedPath, const std::string& out) {
    std::unique_ptr<ParseNode> tree;
    std::string sourceName, err;
    if (!readParseTree(typedPath, tree, sourceName, err)) {
        std::cerr << "error: " << err << "\n";
        return 1;
    }
    std::ostringstream assembly;
    DiagnosticList diagnostics(sourceName);
    if (!CodeGenerator::writeAssembly(*tree, sourceName, assembly, diagnostics)) {
        diagnostics.print(std::cerr);
        std::cerr << "Code generation failed: " << diagnostics.count() << " error(s).\n";
        return 1;
    }
    makeParentDirs(out);
    std::ofstream file(out);
    if (!file) { std::cerr << "error: cannot write '" << out << "'\n"; return 1; }
    file << assembly.str();
    if (!file) { std::cerr << "error: failed writing '" << out << "'\n"; return 1; }
    std::cout << "[codegen] OK  AArch64 assembly -> " << out << "\n";
    return 0;
}

int runClang(const std::vector<std::string>& arguments, const std::string& stageName) {
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const std::string& argument : arguments)
        argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);

    pid_t child = -1;
    const int spawnError = posix_spawnp(&child, "clang", nullptr, nullptr, argv.data(), environ);
    if (spawnError != 0) {
        std::cerr << "error: cannot start clang for " << stageName << ": "
                  << std::strerror(spawnError) << "\n";
        return 1;
    }

    int status = 0;
    while (waitpid(child, &status, 0) == -1) {
        if (errno == EINTR) continue;
        std::cerr << "error: failed while waiting for clang during " << stageName << "\n";
        return 1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::cerr << "error: clang failed during " << stageName << "\n";
        return 1;
    }
    return 0;
}

int runAssemble(const std::string& assemblyPath, const std::string& objectPath) {
    std::error_code fsError;
    if (!std::filesystem::is_regular_file(assemblyPath, fsError) || fsError) {
        std::cerr << "error: assembly input is not a readable file: '" << assemblyPath << "'\n";
        return 1;
    }

    fsError.clear();
    const auto inputCanonical = std::filesystem::weakly_canonical(assemblyPath, fsError);
    if (fsError) {
        std::cerr << "error: cannot resolve assembly input path: '" << assemblyPath << "'\n";
        return 1;
    }
    fsError.clear();
    const auto outputCanonical = std::filesystem::weakly_canonical(objectPath, fsError);
    if (!fsError && inputCanonical == outputCanonical) {
        std::cerr << "error: object output must not overwrite the assembly input\n";
        return 1;
    }

    makeParentDirs(objectPath);
    if (runClang({"clang", "-c", "-arch", "arm64", assemblyPath, "-o", objectPath},
                 "object generation") != 0) return 1;

    std::cout << "[assemble] OK  Mach-O arm64 object -> " << objectPath << "\n";
    return 0;
}

int runLink(const std::vector<std::string>& objectPaths, const std::string& executablePath) {
    if (objectPaths.empty()) {
        std::cerr << "error: linker requires at least one object file\n";
        return 2;
    }

    std::error_code fsError;
    const auto outputCanonical = std::filesystem::weakly_canonical(executablePath, fsError);
    if (fsError) {
        std::cerr << "error: cannot resolve executable output path: '" << executablePath << "'\n";
        return 1;
    }

    std::vector<std::string> arguments = {"clang", "-arch", "arm64"};
    for (const std::string& objectPath : objectPaths) {
        fsError.clear();
        if (!std::filesystem::is_regular_file(objectPath, fsError) || fsError) {
            std::cerr << "error: object input is not a readable file: '" << objectPath << "'\n";
            return 1;
        }
        fsError.clear();
        const auto objectCanonical = std::filesystem::weakly_canonical(objectPath, fsError);
        if (fsError) {
            std::cerr << "error: cannot resolve object input path: '" << objectPath << "'\n";
            return 1;
        }
        if (objectCanonical == outputCanonical) {
            std::cerr << "error: executable output must not overwrite an object input\n";
            return 1;
        }
        arguments.push_back(objectPath);
    }
    arguments.push_back("-o");
    arguments.push_back(executablePath);

    makeParentDirs(executablePath);
    if (runClang(arguments, "linking") != 0) return 1;
    std::cout << "[link] OK  Mach-O arm64 executable -> " << executablePath << "\n";
    return 0;
}

int runBuild(const std::string& sourcePath, const std::string& outDir,
             const std::string& executableOut, bool trace, const std::string& grammarPath) {
    const std::string stem = fileStem(sourcePath);
    const std::string tokensPath = outPath(outDir, stem, ".tokens");
    const std::string parsePath = outPath(outDir, stem, ".parse");
    const std::string symbolsPath = outPath(outDir, stem, ".symbols");
    const std::string typedPath = outPath(outDir, stem, ".typed");
    const std::string assemblyPath = outPath(outDir, stem, ".s");
    const std::string objectPath = outPath(outDir, stem, ".o");
    const std::string executablePath = executableOut.empty()
        ? outPath(outDir, stem, "") : executableOut;

    std::cout << "[build] Starting file-based pipeline for " << sourcePath << "\n";
    if (int rc = runLex(sourcePath, tokensPath)) return rc;
    if (int rc = runParse(tokensPath, parsePath,
                          trace ? outPath(outDir, stem, ".trace") : "", grammarPath)) return rc;
    if (int rc = runSemantic(parsePath, symbolsPath, typedPath)) return rc;
    if (int rc = runCodegen(typedPath, assemblyPath)) return rc;
    if (int rc = runAssemble(assemblyPath, objectPath)) return rc;
    if (int rc = runLink({objectPath}, executablePath)) return rc;
    std::cout << "[build] COMPLETE  executable -> " << executablePath << "\n";
    return 0;
}

int runGrammar(const std::string& out, const std::string& grammarPath) {
    Grammar g;
    std::string err;
    if (!Grammar::load(grammarPath, g, err)) { std::cerr << "error: " << err << "\n"; return 3; }
    if (out.empty()) {
        g.dump(std::cout);
    } else {
        makeParentDirs(out);
        std::ofstream f(out);
        g.dump(f);
        std::cout << "[grammar] report -> " << out << "\n";
    }
    return g.conflicts().empty() ? 0 : 3;
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) { std::cout << kUsage; return 2; }
    std::string cmd = argv[1];
    std::vector<std::string> inputs;
    std::string out, typedOut, outDir = "build", trace, grammarPath = kDefaultGrammar;
    bool traceFlag = false;

    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) out = argv[++i];
        else if (a == "--out-dir" && i + 1 < argc) outDir = argv[++i];
        else if (a == "--grammar" && i + 1 < argc) grammarPath = argv[++i];
        else if (a == "--typed-out" && i + 1 < argc) typedOut = argv[++i];
        else if (a == "--trace") {
            if (cmd == "parse" && i + 1 < argc) trace = argv[++i];
            else traceFlag = true;
        }
        else if (!a.empty() && a[0] != '-') inputs.push_back(a);
        else { std::cerr << "unknown option: " << a << "\n" << kUsage; return 2; }
    }

    if (cmd == "grammar") return runGrammar(out, grammarPath);
    if (cmd == "link") {
        if (inputs.empty()) { std::cout << kUsage; return 2; }
        const std::string stem = fileStem(inputs.front());
        return runLink(inputs, out.empty() ? outPath(outDir, stem, "") : out);
    }
    if (inputs.size() != 1) { std::cout << kUsage; return 2; }
    const std::string& input = inputs.front();
    std::string stem = fileStem(input);

    if (cmd == "build") return runBuild(input, outDir, out, traceFlag, grammarPath);
    if (cmd == "lex")   return runLex(input, out.empty() ? outPath(outDir, stem, ".tokens") : out);
    if (cmd == "parse") return runParse(input, out.empty() ? outPath(outDir, stem, ".parse") : out, trace, grammarPath);
    if (cmd == "semantic") return runSemantic(input,
        out.empty() ? outPath(outDir, stem, ".symbols") : out,
        typedOut.empty() ? outPath(outDir, stem, ".typed") : typedOut);
    if (cmd == "codegen") return runCodegen(input, out.empty() ? outPath(outDir, stem, ".s") : out);
    if (cmd == "assemble") return runAssemble(input, out.empty() ? outPath(outDir, stem, ".o") : out);
    if (cmd == "front") {
        std::string tokensPath = outPath(outDir, stem, ".tokens");
        if (int rc = runLex(input, tokensPath)) return rc;
        return runParse(tokensPath, outPath(outDir, stem, ".parse"),
                        traceFlag ? outPath(outDir, stem, ".trace") : "", grammarPath);
    }
    std::cerr << "unknown command: " << cmd << "\n" << kUsage;
    return 2;
}
