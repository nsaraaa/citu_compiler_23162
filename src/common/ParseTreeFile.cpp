#include "common/ParseTreeFile.h"

#include <fstream>
#include <sstream>

namespace citu {

bool readParseTree(const std::string& path, std::unique_ptr<ParseNode>& root,
                   std::string& sourceName, std::string& error) {
    std::ifstream file(path);
    if (!file) {
        error = "cannot open '" + path + "'";
        return false;
    }

    std::vector<ParseNode*> parents;
    std::string line;
    size_t lineNumber = 0;
    while (std::getline(file, line)) {
        ++lineNumber;
        if (line.empty() || line[0] == '#') {
            const std::string prefix = "# source: ";
            if (line.compare(0, prefix.size(), prefix) == 0)
                sourceName = line.substr(prefix.size());
            continue;
        }

        size_t spaces = 0;
        while (spaces < line.size() && line[spaces] == ' ') ++spaces;
        if (spaces % 2 != 0 || spaces / 2 > parents.size()) {
            error = "invalid parse-tree indentation at line " + std::to_string(lineNumber);
            return false;
        }
        std::string text = line.substr(spaces);
        if (text.empty()) continue;
        auto node = std::make_unique<ParseNode>();
        if (text == "eps") {
            node->symbol = text;
            node->terminal = true;
        } else if (text[0] == '\'') {
            size_t close = text.rfind(") @");
            size_t end = close == std::string::npos ? close : text.rfind("' (", close);
            if (end == std::string::npos || close == std::string::npos) {
                error = "invalid terminal at parse-tree line " + std::to_string(lineNumber);
                return false;
            }
            node->lexeme = text.substr(1, end - 1);
            node->symbol = text.substr(end + 3, close - end - 3);
            std::istringstream pos(text.substr(close + 3));
            char colon;
            if (!(pos >> node->line >> colon >> node->col) || colon != ':') {
                error = "invalid source position at parse-tree line " + std::to_string(lineNumber);
                return false;
            }
            node->terminal = true;
        } else {
            const size_t annotation = text.find(" [type=");
            node->symbol = annotation == std::string::npos ? text : text.substr(0, annotation);
        }

        ParseNode* current = node.get();
        if (spaces == 0) {
            if (root) {
                error = "multiple parse-tree roots";
                return false;
            }
            root = std::move(node);
            parents.clear();
        } else {
            parents.resize(spaces / 2);
            parents.back()->children.push_back(std::move(node));
        }
        parents.push_back(current);
    }

    if (!root) {
        error = "parse-tree file is empty";
        return false;
    }
    return true;
}

} // namespace citu
