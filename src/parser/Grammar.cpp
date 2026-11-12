#include "parser/Grammar.h"
#include <sstream>
#include <fstream>

namespace citu {

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t");
    size_t b = s.find_last_not_of(" \t");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

void Grammar::add(const std::string& rule) {
    size_t arrow = rule.find("->");
    std::string lhs = trim(rule.substr(0, arrow));
    std::istringstream ss(rule.substr(arrow + 2));
    std::vector<std::string> rhs;
    std::string w;
    auto flush = [&]() {
        prods_.push_back({static_cast<int>(prods_.size()) + 1, lhs, rhs});
        rhs.clear();
    };
    while (ss >> w) {
        if (w == "|") flush();
        else if (w != "eps") rhs.push_back(w);
    }
    flush();
    if (start_.empty()) start_ = lhs;
    if (nts_.insert(lhs).second) ntOrder_.push_back(lhs);
}

std::set<std::string> Grammar::firstOfSeq(const std::vector<std::string>& rhs, size_t from) const {
    std::set<std::string> r;
    bool allEps = true;
    for (size_t i = from; i < rhs.size(); ++i) {
        const std::string& s = rhs[i];
        if (!isNonTerminal(s)) { r.insert(s); allEps = false; break; }
        const auto& f = first_.at(s);
        for (const auto& x : f) if (x != "eps") r.insert(x);
        if (!f.count("eps")) { allEps = false; break; }
    }
    if (allEps) r.insert("eps");
    return r;
}

void Grammar::finalize() {
    for (const auto& nt : nts_) { first_[nt]; follow_[nt]; }

    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& p : prods_)
            for (const auto& x : firstOfSeq(p.rhs, 0))
                if (first_[p.lhs].insert(x).second) changed = true;
    }

    follow_[start_].insert("$");
    changed = true;
    while (changed) {
        changed = false;
        for (const auto& p : prods_) {
            for (size_t i = 0; i < p.rhs.size(); ++i) {
                const std::string& b = p.rhs[i];
                if (!isNonTerminal(b)) continue;
                auto f = firstOfSeq(p.rhs, i + 1);
                for (const auto& x : f)
                    if (x != "eps" && follow_[b].insert(x).second) changed = true;
                if (f.count("eps"))
                    for (const auto& x : follow_[p.lhs])
                        if (follow_[b].insert(x).second) changed = true;
            }
        }
    }

    auto put = [&](const Production& p, const std::string& t) {
        auto& cell = table_[p.lhs][t];
        if (cell != 0 && cell != p.id)
            conflicts_.push_back("LL(1) conflict at [" + p.lhs + ", " + t + "]: productions " +
                                 std::to_string(cell) + " and " + std::to_string(p.id));
        else
            cell = p.id;
    };
    for (const auto& p : prods_) {
        auto f = firstOfSeq(p.rhs, 0);
        for (const auto& t : f) if (t != "eps") put(p, t);
        if (f.count("eps")) for (const auto& t : follow_[p.lhs]) put(p, t);
    }
}

const Production* Grammar::lookup(const std::string& nt, const std::string& term) const {
    auto r = table_.find(nt);
    if (r == table_.end()) return nullptr;
    auto c = r->second.find(term);
    if (c == r->second.end()) return nullptr;
    return &prods_[c->second - 1];
}

std::vector<std::string> Grammar::expected(const std::string& nt) const {
    std::vector<std::string> v;
    auto r = table_.find(nt);
    if (r != table_.end()) for (const auto& kv : r->second) v.push_back(kv.first);
    return v;
}

void Grammar::dump(std::ostream& os) const {
    os << "CITU LL(1) GRAMMAR\n==================\nStart symbol: " << start_ << "\n\nPRODUCTIONS\n";
    for (const auto& p : prods_) {
        os << "  " << p.id << ": " << p.lhs << " ->";
        if (p.rhs.empty()) os << " eps";
        for (const auto& s : p.rhs) os << " " << s;
        os << "\n";
    }
    auto printSets = [&](const char* title, const std::map<std::string, std::set<std::string>>& m) {
        os << "\n" << title << "\n";
        for (const auto& nt : ntOrder_) {
            os << "  " << nt << " = {";
            bool firstItem = true;
            for (const auto& x : m.at(nt)) { os << (firstItem ? " " : ", ") << x; firstItem = false; }
            os << " }\n";
        }
    };
    printSets("FIRST SETS", first_);
    printSets("FOLLOW SETS", follow_);
    os << "\nLL(1) CONFLICTS: " << (conflicts_.empty() ? "none" : "") << "\n";
    for (const auto& c : conflicts_) os << "  " << c << "\n";
}

bool Grammar::load(const std::string& path, Grammar& out, std::string& error) {
    std::ifstream f(path);
    if (!f) { error = "cannot open grammar file '" + path + "'"; return false; }

    Grammar g;
    std::string line, current;
    int lineNo = 0, currentLine = 0;

    auto flush = [&]() -> bool {
        if (current.empty()) return true;
        if (current.find("->") == std::string::npos) {
            error = path + ":" + std::to_string(currentLine) + ": rule is missing '->'";
            return false;
        }
        g.add(current);
        current.clear();
        return true;
    };

    while (std::getline(f, line)) {
        ++lineNo;
        size_t hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        line = trim(line);
        if (line.empty()) continue;
        if (line[0] == '|') {
            if (current.empty()) {
                error = path + ":" + std::to_string(lineNo) + ": '|' continuation with no preceding rule";
                return false;
            }
            current += " " + line;
        } else {
            if (!flush()) return false;
            current = line;
            currentLine = lineNo;
        }
    }
    if (!flush()) return false;
    if (g.prods_.empty()) { error = "grammar file '" + path + "' contains no rules"; return false; }

    g.finalize();
    out = std::move(g);
    return true;
}

} // namespace citu