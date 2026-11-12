#pragma once
#include <map>
#include <ostream>
#include <set>
#include <string>
#include <vector>

namespace citu {

struct Production {
    int id;                          // 1-based, matches dump output
    std::string lhs;
    std::vector<std::string> rhs;    // empty = epsilon
};

class Grammar {
public:

    static bool load(const std::string& path, Grammar& out, std::string& error);

    void add(const std::string& rule);   // "A -> B C | D | eps"
    void finalize();

    bool isNonTerminal(const std::string& s) const { return nts_.count(s) > 0; }
    const Production* lookup(const std::string& nt, const std::string& term) const;
    std::vector<std::string> expected(const std::string& nt) const;
    const std::string& startSymbol() const { return start_; }
    const std::vector<Production>& productions() const { return prods_; }
    const std::vector<std::string>& conflicts() const { return conflicts_; }
    void dump(std::ostream& os) const;

private:
    std::vector<Production> prods_;
    std::set<std::string> nts_;
    std::vector<std::string> ntOrder_;
    std::string start_;
    std::map<std::string, std::set<std::string>> first_, follow_;
    std::map<std::string, std::map<std::string, int>> table_;
    std::vector<std::string> conflicts_;

    std::set<std::string> firstOfSeq(const std::vector<std::string>& rhs, size_t from) const;
};

} // namespace citu