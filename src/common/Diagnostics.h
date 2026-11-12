#pragma once
#include <iostream>
#include <string>
#include <vector>

namespace citu {

struct Diagnostic {
    std::string stage;
    int line;
    int col;
    std::string message;
};

class DiagnosticList {
public:
    explicit DiagnosticList(std::string file) : file_(std::move(file)) {}

    void error(const std::string& stage, int line, int col, const std::string& msg) {
        items_.push_back({stage, line, col, msg});
    }
    bool hasErrors() const { return !items_.empty(); }
    size_t count() const { return items_.size(); }

    void print(std::ostream& os) const {
        for (const auto& d : items_)
            os << file_ << ":" << d.line << ":" << d.col
               << ": error [" << d.stage << "]: " << d.message << "\n";
    }

private:
    std::string file_;
    std::vector<Diagnostic> items_;
};

} // namespace citu