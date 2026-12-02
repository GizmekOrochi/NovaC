#include "novac/engine/syntax/Lexer.hpp"
#include <algorithm>
#include <bitset>
#include <cctype>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <limits>
#include <queue>
#include <utility>

namespace novac::lexer {
namespace {
using Match = std::optional<TokenRuleMatch>;
using Kind = token::Kind;
using Bytes = std::bitset<256>;
using Entry = LexerRegistry::TokenRuleEntry;
using Status = registry::RegisterStatus;
using Policy = registry::DuplicatePolicy;
bool startId(unsigned char c) {
    return std::isalpha(c) || c == '_';
}
bool continueId(unsigned char c) {
    return std::isalnum(c) || c == '_';
}
[[noreturn]] void config(std::string message) {
    throw std::runtime_error("LexerRegistry: " + message);
}
TokenRuleMatch matched(std::size_t n, Kind kind = Kind::Symbol, std::string text = {}) {
    return {n, kind, std::move(text)};
}
TokenRuleMatch error(std::size_t n, std::string code, std::string message) {
    auto m = matched(n);
    m.disposition = MatchDisposition::Error;
    m.code = std::move(code);
    m.message = std::move(message);
    return m;
}
TokenRuleMatch skipped(std::size_t n) {
    auto m = matched(n);
    m.disposition = MatchDisposition::Skip;
    return m;
}
// Thompson NFA; byte classes and epsilon edges. Each scan keeps its own active set.
struct PatternNode {
    enum Form { Byte, Sequence, Choice, Repeat } form{Byte};
    Bytes bytes;
    std::vector<PatternNode> children;
    int low{}, high{}; // -1 means unbounded
};
struct PatternReader {
    std::string_view text;
    std::size_t pos{};
    int depth{};
    char peek() const {
        return pos < text.size() ? text[pos] : '\0';
    }
    bool eat(char c) {
        if (pos < text.size() && text[pos] == c) {
            ++pos;
            return true;
        }
        return false;
    }
    char take() {
        if (pos == text.size())
            config("incomplete regex");
        return text[pos++];
    }
    unsigned char byte() {
        char c = take();
        if (c != '\\')
            return static_cast<unsigned char>(c);
        c = take();
        if (c == 'n')
            return '\n';
        if (c == 'r')
            return '\r';
        if (c == 't')
            return '\t';
        if (c == 'x') {
            unsigned n = 0;
            for (int i = 0; i < 2; ++i) {
                char h = take();
                if (!std::isxdigit(static_cast<unsigned char>(h)))
                    config("invalid hex escape");
                n = n * 16 + (h <= '9' ? h - '0' : std::tolower(static_cast<unsigned char>(h)) - 'a' + 10);
            }
            return n;
        }
        if (std::isalnum(static_cast<unsigned char>(c)))
            config("unsupported regex escape");
        return static_cast<unsigned char>(c);
    }
    int number() {
        int n = 0;
        if (!std::isdigit(static_cast<unsigned char>(peek())))
            config("missing repetition bound");
        while (std::isdigit(static_cast<unsigned char>(peek()))) {
            n = n * 10 + take() - '0';
            if (n > 1024)
                config("repetition limit");
        }
        return n;
    }
    PatternNode atom() {
        if (eat('(')) {
            if (++depth > 128)
                config("regex nesting limit");
            auto n = choice();
            --depth;
            if (!eat(')'))
                config("missing )");
            return n;
        }
        PatternNode n;
        if (eat('.')) {
            n.bytes.set();
            n.bytes.reset('\n');
        } else if (eat('[')) {
            bool neg = eat('^');
            bool any = false;
            while (pos < text.size() && peek() != ']') {
                auto a = byte();
                auto b = a;
                if (peek() == '-' && pos + 1 < text.size() && text[pos + 1] != ']') {
                    ++pos;
                    b = byte();
                    if (b < a)
                        config("invalid byte range");
                }
                for (unsigned i = a; i <= b; ++i)
                    n.bytes.set(i);
                any = true;
            }
            if (!eat(']') || !any)
                config("invalid byte class");
            if (neg)
                n.bytes.flip();
        } else {
            if (pos == text.size() || std::string_view("^$*+?{}|)").find(peek()) != std::string_view::npos)
                config("unsupported or misplaced regex operator");
            n.bytes.set(byte());
        }
        return n;
    }
    PatternNode repeat() {
        auto n = atom();
        int lo = 0, hi = 0;
        if (eat('?'))
            hi = 1;
        else if (eat('*'))
            hi = -1;
        else if (eat('+')) {
            lo = 1;
            hi = -1;
        } else if (eat('{')) {
            lo = number();
            hi = lo;
            if (eat(','))
                hi = peek() == '}' ? -1 : number();
            if (!eat('}') || (hi >= 0 && hi < lo))
                config("invalid repetition");
        } else
            return n;
        PatternNode p;
        p.form = PatternNode::Repeat;
        p.low = lo;
        p.high = hi;
        p.children.push_back(std::move(n));
        return p;
    }
    PatternNode sequence() {
        PatternNode n;
        n.form = PatternNode::Sequence;
        while (pos < text.size() && peek() != ')' && peek() != '|')
            n.children.push_back(repeat());
        return n;
    }
    PatternNode choice() {
        PatternNode n;
        n.form = PatternNode::Choice;
        n.children.push_back(sequence());
        while (eat('|'))
            n.children.push_back(sequence());
        return n;
    }
};
struct Automaton {
    struct State {
        std::vector<int> epsilon;
        Bytes bytes;
        int next{-1};
    };
    std::vector<State> states;
    std::vector<std::vector<int>> incomingEpsilon;
    int initial{}, final{};
    int state() {
        if (states.size() >= 8192)
            config("regex state limit");
        states.emplace_back();
        return static_cast<int>(states.size() - 1);
    }
    void edge(int a, int b) {
        states[a].epsilon.push_back(b);
    }
    std::pair<int, int> build(const PatternNode &n) {
        int a = state(), b = state();
        if (n.form == PatternNode::Byte) {
            states[a].bytes = n.bytes;
            states[a].next = b;
        } else if (n.form == PatternNode::Choice) {
            for (auto &x : n.children) {
                auto [s, t] = build(x);
                edge(a, s);
                edge(t, b);
            }
        } else if (n.form == PatternNode::Sequence) {
            int p = a;
            for (auto &x : n.children) {
                auto [s, t] = build(x);
                edge(p, s);
                p = t;
            }
            edge(p, b);
        } else {
            int p = a;
            for (int i = 0; i < n.low; ++i) {
                auto [s, t] = build(n.children[0]);
                edge(p, s);
                p = t;
            }
            if (n.high < 0) {
                auto [s, t] = build(n.children[0]);
                edge(p, b);
                edge(p, s);
                edge(t, p);
            } else {
                for (int i = n.low; i < n.high; ++i) {
                    edge(p, b);
                    auto [s, t] = build(n.children[0]);
                    edge(p, s);
                    p = t;
                }
                edge(p, b);
            }
        }
        return {a, b};
    }
    void closure(std::vector<int> &list, std::vector<std::size_t> &seen, int s,
                 std::size_t generation) const {
        if (seen[s] == generation)
            return;
        seen[s] = generation;
        list.push_back(s);
        for (std::size_t i = list.size() - 1; i < list.size(); ++i)
            for (int t : states[list[i]].epsilon)
                if (seen[t] != generation) {
                    seen[t] = generation;
                    list.push_back(t);
                }
    }
    explicit Automaton(std::string_view pattern, bool allowNullable = false) {
        if (pattern.size() > 32768)
            config("regex size limit");
        PatternReader p{pattern};
        auto tree = p.choice();
        if (p.pos != pattern.size())
            config("invalid regex");
        auto [a, b] = build(tree);
        initial = a;
        final = b;
        incomingEpsilon.resize(states.size());
        for (std::size_t from = 0; from < states.size(); ++from)
            for (int to : states[from].epsilon)
                incomingEpsilon[to].push_back(static_cast<int>(from));
        std::vector<int> v;
        std::vector<std::size_t> seen(states.size());
        closure(v, seen, a, 1);
        if (seen[b] && !allowNullable)
            config("nullable regex");
    }
    std::size_t match(std::string_view text, std::size_t &examined) const {
        examined = 0;
        std::vector<int> current, next;
        std::vector<std::size_t> seen(states.size());
        closure(current, seen, initial, 1);
        std::size_t best = 0;
        for (std::size_t i = 0; i < text.size() && !current.empty(); ++i) {
            ++examined;
            next.clear();
            const auto generation = i + 2;
            for (int s : current) {
                auto &st = states[s];
                if (st.next >= 0 && st.bytes.test(static_cast<unsigned char>(text[i])))
                    closure(next, seen, st.next, generation);
            }
            if (seen[final] == generation)
                best = i + 1;
            current.swap(next);
        }
        return best;
    }

    // Compute maximal accepted lengths for every suffix in one reverse pass.
    // Each state stores its furthest accepting endpoint (encoded as index + 1,
    // with zero meaning unreachable). Reverse epsilon propagation settles the
    // largest endpoints first, including across epsilon cycles.
    std::vector<std::size_t> suffixMatches(std::string_view text) const {
        std::vector<std::size_t> lengths(text.size());
        std::vector<std::size_t> next(states.size()), current(states.size());
        using Candidate = std::pair<std::size_t, int>;
        std::vector<Candidate> work;
        work.reserve(states.size());
        for (std::size_t pos = text.size();; --pos) {
            std::fill(current.begin(), current.end(), 0);
            work.clear();
            current[final] = pos + 1;
            if (pos < text.size()) {
                const auto byte = static_cast<unsigned char>(text[pos]);
                for (std::size_t i = 0; i < states.size(); ++i) {
                    const auto &state = states[i];
                    if (state.next >= 0 && state.bytes.test(byte))
                        current[i] = std::max(current[i], next[state.next]);
                }
            }
            for (std::size_t i = 0; i < current.size(); ++i)
                if (current[i])
                    work.emplace_back(current[i], static_cast<int>(i));
            std::make_heap(work.begin(), work.end());
            while (!work.empty()) {
                std::pop_heap(work.begin(), work.end());
                const auto [endpoint, state] = work.back();
                work.pop_back();
                if (current[state] != endpoint)
                    continue;
                for (int predecessor : incomingEpsilon[state]) {
                    if (current[predecessor] >= endpoint)
                        continue;
                    current[predecessor] = endpoint;
                    work.emplace_back(endpoint, predecessor);
                    std::push_heap(work.begin(), work.end());
                }
            }
            if (pos < text.size() && current[initial] > pos + 1)
                lengths[pos] = current[initial] - pos - 1;
            if (pos == 0)
                break;
            next.swap(current);
        }
        return lengths;
    }
};

// Stored in the compiled registry, but all lookahead caches belong to a scan.
struct RegexRecognizer {
    std::shared_ptr<const Automaton> automaton;
    Match operator()(std::string_view text) const {
        std::size_t examined;
        const auto length = automaton->match(text, examined);
        return length ? Match{matched(length)} : std::nullopt;
    }
};

struct RegexLookahead {
    std::size_t start{};
    std::vector<std::size_t> lengths;
};

std::string expand(std::string_view text, const std::unordered_map<std::string, std::string> &patterns,
                   std::vector<std::string> &stack) {
    if (stack.size() > 128 || text.size() > 32768)
        config("fragment expansion limit");
    std::string out;
    bool cls = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '\\') {
            out += c;
            if (i + 1 < text.size())
                out += text[++i];
            continue;
        }
        if (c == '[' && !cls)
            cls = true;
        else if (c == ']' && cls)
            cls = false;
        if (!cls && c == '{' && i + 1 < text.size() &&
            (std::isalpha(static_cast<unsigned char>(text[i + 1])) || text[i + 1] == '_')) {
            auto end = text.find('}', i + 1);
            if (end == text.npos)
                config("unclosed fragment");
            std::string name{text.substr(i + 1, end - i - 1)};
            auto it = patterns.find(name);
            if (it == patterns.end())
                config("unknown fragment " + name);
            if (std::find(stack.begin(), stack.end(), name) != stack.end())
                config("cyclic fragment " + name);
            stack.push_back(name);
            out += '(';
            out += expand(it->second, patterns, stack);
            out += ')';
            stack.pop_back();
            i = end;
        } else
            out += c;
        if (out.size() > 32768)
            config("fragment expansion limit");
    }
    if (out.size() > 32768)
        config("fragment expansion limit");
    return out;
}
} // namespace
LexerRegistry::LexerRegistry(Policy p, LexerDefaults d, SelectionPolicy s)
    : defaults_(d), policy_(s), identifiers_(d == LexerDefaults::Legacy), identifierStart_(startId),
      identifierContinue_(continueId), lineCommentPrefix_(d == LexerDefaults::Legacy ? "//" : ""),
      blockCommentBegin_(d == LexerDefaults::Legacy ? "/*" : ""),
      blockCommentEnd_(d == LexerDefaults::Legacy ? "*/" : ""), duplicatePolicy_(p) {
}
LexerRegistry::LexerRegistry(const LexerRegistry &other)
    : revision_(other.revision_), compiled_(other.compiled_), patterns_(other.patterns_),
      modes_(other.modes_), defaults_(other.defaults_), policy_(other.policy_),
      identifiers_(other.identifiers_), keywords_(other.keywords_), symbols_(other.symbols_),
      tokenRules_(other.tokenRules_), nextTokenRuleOrder_(other.nextTokenRuleOrder_),
      identifierStart_(other.identifierStart_), identifierContinue_(other.identifierContinue_),
      lineCommentPrefix_(other.lineCommentPrefix_), blockCommentBegin_(other.blockCommentBegin_),
      blockCommentEnd_(other.blockCommentEnd_), duplicatePolicy_(other.duplicatePolicy_) {
}

LexerRegistry &LexerRegistry::operator=(LexerRegistry other) {
    if (activeScans_)
        config("Assignment during lexical scan");
    using std::swap;
    swap(revision_, other.revision_);
    swap(compiled_, other.compiled_);
    swap(patterns_, other.patterns_);
    swap(modes_, other.modes_);
    swap(defaults_, other.defaults_);
    swap(policy_, other.policy_);
    swap(identifiers_, other.identifiers_);
    swap(keywords_, other.keywords_);
    swap(symbols_, other.symbols_);
    swap(tokenRules_, other.tokenRules_);
    swap(nextTokenRuleOrder_, other.nextTokenRuleOrder_);
    swap(identifierStart_, other.identifierStart_);
    swap(identifierContinue_, other.identifierContinue_);
    swap(lineCommentPrefix_, other.lineCommentPrefix_);
    swap(blockCommentBegin_, other.blockCommentBegin_);
    swap(blockCommentEnd_, other.blockCommentEnd_);
    swap(duplicatePolicy_, other.duplicatePolicy_);
    return *this;
}

void LexerRegistry::ensureMutable() const {
    if (activeScans_)
        config("Mutation during lexical scan");
}
void LexerRegistry::markChanged() {
    compiled_.reset();
    revision_ = std::make_shared<const int>(0);
}
Status LexerRegistry::add(Entry e) {
    ensureMutable();
    if (e.id.empty())
        config("empty rule id");
    auto it = std::find_if(tokenRules_.begin(), tokenRules_.end(), [&](auto &x) { return x.id == e.id; });
    if (it != tokenRules_.end()) {
        if (duplicatePolicy_ == Policy::Error)
            config("duplicate rule " + e.id);
        if (duplicatePolicy_ == Policy::Ignore)
            return Status::Ignored;
        e.registrationOrder = it->registrationOrder;
        markChanged();
        *it = std::move(e);
        return Status::Replaced;
    }
    markChanged();
    e.registrationOrder = nextTokenRuleOrder_++;
    tokenRules_.push_back(std::move(e));
    return Status::Inserted;
}
Status LexerRegistry::tokenRule(std::string id, int p, TokenRuleFn fn) {
    if (!fn)
        config("empty callback");
    return add({std::move(id), p, 0, std::move(fn)});
}
Status LexerRegistry::literal(std::string id, ids::TokenKind k, std::string text, int p) {
    if (k.value.empty() || k.value == "$end" || text.empty())
        config("invalid literal");
    Entry e{std::move(id), p};
    e.category = std::move(k.value);
    e.expression = std::move(text);
    e.form = RuleForm::Literal;
    return add(std::move(e));
}
Status LexerRegistry::regex(std::string id, ids::TokenKind k, std::string text, int p) {
    if (k.value.empty() || k.value == "$end")
        config("invalid category");
    Entry e{std::move(id), p};
    e.category = std::move(k.value);
    e.expression = std::move(text);
    e.form = RuleForm::Regex;
    return add(std::move(e));
}
Status LexerRegistry::recognize(std::string id, ids::TokenKind k, TokenRuleFn fn, int p) {
    if (k.value.empty() || k.value == "$end" || !fn)
        config("invalid recognizer");
    Entry e{std::move(id), p, 0, std::move(fn)};
    e.category = std::move(k.value);
    return add(std::move(e));
}
Status LexerRegistry::skipLiteral(std::string id, std::string text, int p) {
    if (text.empty())
        config("empty literal");
    Entry e{std::move(id), p};
    e.expression = std::move(text);
    e.form = RuleForm::Literal;
    e.disposition = MatchDisposition::Skip;
    return add(std::move(e));
}
Status LexerRegistry::skipRegex(std::string id, std::string text, int p) {
    Entry e{std::move(id), p};
    e.expression = std::move(text);
    e.form = RuleForm::Regex;
    e.disposition = MatchDisposition::Skip;
    return add(std::move(e));
}
Status LexerRegistry::skipRule(std::string id, TokenRuleFn fn, int p) {
    if (!fn)
        config("empty callback");
    Entry e{std::move(id), p, 0, std::move(fn)};
    e.disposition = MatchDisposition::Skip;
    return add(std::move(e));
}
void LexerRegistry::pattern(std::string n, std::string p) {
    ensureMutable();
    if (n.empty())
        config("empty fragment name");
    if (patterns_.contains(n)) {
        if (duplicatePolicy_ == Policy::Error)
            config("duplicate fragment " + n);
        if (duplicatePolicy_ == Policy::Ignore)
            return;
    }
    markChanged();
    patterns_[std::move(n)] = std::move(p);
}
void LexerRegistry::mode(std::string n) {
    ensureMutable();
    if (n.empty())
        config("empty mode");
    if (modes_.insert(std::move(n)).second)
        markChanged();
}
void LexerRegistry::setMode(std::string id, std::string active, ModeTransition transition,
                            std::string target) {
    ensureMutable();
    for (auto &e : tokenRules_)
        if (e.id == id) {
            if (e.mode == active && e.transition == transition && e.target == target)
                return;
            markChanged();
            e.mode = std::move(active);
            e.transition = transition;
            e.target = std::move(target);
            return;
        }
    config("unknown rule " + id);
}
void LexerRegistry::removeRule(const std::string &id) {
    ensureMutable();
    auto it = std::find_if(tokenRules_.begin(), tokenRules_.end(), [&](auto &e) { return e.id == id; });
    if (it == tokenRules_.end())
        config("unknown rule " + id);
    markChanged();
    tokenRules_.erase(it);
}
void LexerRegistry::replaceRule(const std::string &id, Entry e) {
    if (activeScans_)
        config("Mutation during lexical scan");
    auto next = *this;
    next.markChanged();
    for (auto &old : next.tokenRules_)
        if (old.id == id) {
            e.id = id;
            e.category = old.category;
            e.registrationOrder = old.registrationOrder;
            e.group = old.group;
            old = std::move(e);
            next.validate();
            *this = std::move(next);
            return;
        }
    config("unknown rule " + id);
}
void LexerRegistry::install(const LexerRegistry &other, bool validateNow) {
    if (activeScans_)
        config("Mutation during lexical scan");
    auto next = *this;
    next.markChanged();
    if (other.defaults_ == LexerDefaults::Legacy)
        next.defaults_ = LexerDefaults::Legacy;
    if (other.identifiers_) {
        next.identifiers_ = true;
        next.identifierStart_ = other.identifierStart_;
        next.identifierContinue_ = other.identifierContinue_;
    }
    if (!other.lineCommentPrefix_.empty())
        next.lineCommentPrefix_ = other.lineCommentPrefix_;
    if (!other.blockCommentBegin_.empty()) {
        next.blockCommentBegin_ = other.blockCommentBegin_;
        next.blockCommentEnd_ = other.blockCommentEnd_;
    }
    for (auto &m : other.modes_)
        next.mode(m);
    for (auto &[n, p] : other.patterns_)
        next.pattern(n, p);
    for (auto &e : other.tokenRules_)
        next.add(e);
    for (auto &k : other.keywords_)
        next.keyword(k);
    for (auto &s : other.symbols_)
        next.symbol(s);
    if (validateNow)
        next.validate();
    *this = std::move(next);
}
Status LexerRegistry::keyword(std::string k) {
    ensureMutable();
    if (k.empty())
        config("empty keyword");
    if (!keywords_.insert(k).second) {
        if (duplicatePolicy_ == Policy::Error)
            config("duplicate keyword " + k);
        return duplicatePolicy_ == Policy::Replace ? Status::Replaced : Status::Ignored;
    }
    markChanged();
    return Status::Inserted;
}
Status LexerRegistry::symbol(std::string s) {
    ensureMutable();
    if (s.empty())
        config("empty symbol");
    if (std::find(symbols_.begin(), symbols_.end(), s) != symbols_.end()) {
        if (duplicatePolicy_ == Policy::Error)
            config("duplicate symbol " + s);
        return duplicatePolicy_ == Policy::Replace ? Status::Replaced : Status::Ignored;
    }
    markChanged();
    symbols_.push_back(std::move(s));
    std::sort(symbols_.begin(), symbols_.end(),
              [](auto &a, auto &b) { return a.size() != b.size() ? a.size() > b.size() : a < b; });
    return Status::Inserted;
}
void LexerRegistry::setIdentifierRules(IdentifierStartPredicate a, IdentifierContinuePredicate b) {
    ensureMutable();
    if (!a || !b)
        config("empty identifier predicate");
    markChanged();
    identifierStart_ = std::move(a);
    identifierContinue_ = std::move(b);
    identifiers_ = true;
}
void LexerRegistry::setLineCommentPrefix(std::string p) {
    ensureMutable();
    if (lineCommentPrefix_ == p)
        return;
    markChanged();
    lineCommentPrefix_ = std::move(p);
}
void LexerRegistry::setBlockCommentDelimiters(std::string a, std::string b) {
    ensureMutable();
    if (a.empty() != b.empty())
        config("incomplete comment delimiters");
    if (blockCommentBegin_ == a && blockCommentEnd_ == b)
        return;
    markChanged();
    blockCommentBegin_ = std::move(a);
    blockCommentEnd_ = std::move(b);
}
bool LexerRegistry::isKeyword(const std::string &s) const {
    return keywords_.contains(s);
}
bool LexerRegistry::isIdentifierStart(unsigned char c) const {
    return identifierStart_(c);
}
bool LexerRegistry::isIdentifierContinue(unsigned char c) const {
    return identifierContinue_(c);
}
const std::vector<std::string> &LexerRegistry::symbols() const {
    return symbols_;
}
const std::vector<Entry> &LexerRegistry::tokenRules() const noexcept {
    return tokenRules_;
}
const std::string &LexerRegistry::lineCommentPrefix() const {
    return lineCommentPrefix_;
}
const std::string &LexerRegistry::blockCommentBegin() const {
    return blockCommentBegin_;
}
const std::string &LexerRegistry::blockCommentEnd() const {
    return blockCommentEnd_;
}
const std::vector<Entry> &LexerRegistry::compiledRules() const {
    if (!compiled_)
        compiled_ = buildRules();
    return *compiled_;
}
std::vector<Entry> LexerRegistry::buildRules() const {
    auto rules = tokenRules_;
    std::vector<std::string> stack;
    for (auto &[n, p] : patterns_) {
        stack = {n};
        Automaton checked(expand(p, patterns_, stack), true);
    }
    stack.clear();
    for (auto &e : rules) {
        if (e.form < RuleForm::Literal || e.form > RuleForm::Function ||
            e.disposition < MatchDisposition::Emit || e.disposition > MatchDisposition::Error ||
            e.transition < ModeTransition::None || e.transition > ModeTransition::Switch)
            config("Invalid rule metadata in " + e.id);
        if (!modes_.contains(e.mode) ||
            ((e.transition == ModeTransition::Push || e.transition == ModeTransition::Switch) &&
             !modes_.contains(e.target)))
            config("unknown mode in " + e.id);
        if (e.category == "$end")
            config("reserved EOF category");
        if (e.form != RuleForm::Function && e.disposition == MatchDisposition::Emit && e.category.empty())
            config("Missing lexical category in " + e.id);
        if (e.form == RuleForm::Regex) {
            auto nfa = std::make_shared<const Automaton>(expand(e.expression, patterns_, stack));
            e.fn = RegexRecognizer{std::move(nfa)};
        } else if (e.form == RuleForm::Literal) {
            if (e.expression.empty())
                config("empty literal");
            e.fn = [text = e.expression](std::string_view s) -> Match {
                if (s.starts_with(text))
                    return matched(text.size());
                return {};
            };
        }
        if (!e.fn)
            config("missing recognizer " + e.id);
    }
    auto addLegacy = [&](int group, TokenRuleFn fn) {
        Entry e;
        e.id = "$legacy";
        e.group = group;
        e.fn = std::move(fn);
        e.registrationOrder = rules.size() + nextTokenRuleOrder_;
        rules.push_back(std::move(e));
    };
    if (defaults_ == LexerDefaults::Legacy)
        addLegacy(0, [](std::string_view s) -> Match {
            std::size_t n = 0;
            while (n < s.size() && std::isspace(static_cast<unsigned char>(s[n])))
                ++n;
            if (n)
                return skipped(n);
            return {};
        });
    if (!lineCommentPrefix_.empty())
        addLegacy(1, [p = lineCommentPrefix_](std::string_view s) -> Match {
            if (!s.starts_with(p))
                return {};
            auto n = s.find('\n', p.size());
            return skipped(n == s.npos ? s.size() : n);
        });
    if (!blockCommentBegin_.empty())
        addLegacy(1, [a = blockCommentBegin_, b = blockCommentEnd_](std::string_view s) -> Match {
            if (!s.starts_with(a))
                return {};
            auto n = s.find(b, a.size());
            if (n == s.npos)
                return error(s.size(), "lexer.unterminated-comment", "Unterminated block comment");
            return skipped(n + b.size());
        });
    if (identifiers_)
        addLegacy(3,
                  [start = identifierStart_, cont = identifierContinue_,
                   words = keywords_](std::string_view s) -> Match {
                      if (!start(static_cast<unsigned char>(s[0])))
                          return {};
                      std::size_t n = 1;
                      while (n < s.size() && cont(static_cast<unsigned char>(s[n])))
                          ++n;
                      std::string text{s.substr(0, n)};
                      auto kind = words.contains(text) ? Kind::Keyword : Kind::Identifier;
                      return matched(n, kind, std::move(text));
                  });
    else {
        std::vector<std::string> ordered(keywords_.begin(), keywords_.end());
        std::sort(ordered.begin(), ordered.end(),
                  [](auto &a, auto &b) { return a.size() != b.size() ? a.size() > b.size() : a < b; });
        for (auto &k : ordered) {
            addLegacy(3, [k](std::string_view s) -> Match {
                if (s.starts_with(k))
                    return matched(k.size(), Kind::Keyword, k);
                return {};
            });
            rules.back().form = RuleForm::Literal;
        }
    }
    auto suffix = [start = identifierStart_, cont = identifierContinue_](std::string_view s,
                                                                         TokenRuleMatch m) {
        auto n = m.length;
        if (n < s.size() && s[n] == '_') {
            ++n;
            if (n == s.size() || !start(static_cast<unsigned char>(s[n])))
                return error(n, "lexer.invalid-suffix", "Invalid literal suffix");
            while (n < s.size() && cont(static_cast<unsigned char>(s[n])))
                ++n;
            m.suffix = s.substr(m.length, n - m.length);
            m.length = n;
        }
        return m;
    };
    if (defaults_ == LexerDefaults::Legacy) {
        addLegacy(4, [suffix](std::string_view s) -> Match {
            std::size_t n = 0;
            while (n < s.size() && std::isdigit(static_cast<unsigned char>(s[n])))
                ++n;
            if (!n)
                return {};
            bool f = n + 1 < s.size() && s[n] == '.' && std::isdigit(static_cast<unsigned char>(s[n + 1]));
            if (f) {
                ++n;
                while (n < s.size() && std::isdigit(static_cast<unsigned char>(s[n])))
                    ++n;
            }
            return suffix(s, matched(n, f ? Kind::Float : Kind::Integer, std::string{s.substr(0, n)}));
        });
        addLegacy(5, [suffix](std::string_view s) -> Match {
            if (s[0] != '"')
                return {};
            std::string text;
            std::size_t n = 1;
            while (n < s.size() && s[n] != '"') {
                char c = s[n++];
                if (c == '\n')
                    return error(n, "lexer.unterminated-string", "Unterminated string literal");
                if (c == '\\') {
                    if (n == s.size())
                        return error(n, "lexer.unterminated-escape", "Unterminated escape sequence");
                    switch (c = s[n++]) {
                    case 'n':
                        c = '\n';
                        break;
                    case 'r':
                        c = '\r';
                        break;
                    case 't':
                        c = '\t';
                        break;
                    case '"':
                    case '\\':
                        break;
                    default:
                        return error(n, "lexer.invalid-escape", "Unsupported escape sequence");
                    }
                }
                text += c;
            }
            if (n == s.size())
                return error(n, "lexer.unterminated-string", "Unterminated string literal");
            return suffix(s, matched(n + 1, Kind::String, std::move(text)));
        });
    }
    for (auto &s : symbols_) {
        addLegacy(6, [s](std::string_view v) -> Match {
            if (v.starts_with(s))
                return matched(s.size(), Kind::Symbol, s);
            return {};
        });
        rules.back().form = RuleForm::Literal;
    }
    std::stable_sort(rules.begin(), rules.end(), [](auto &a, auto &b) {
        if (a.group != b.group)
            return a.group < b.group;
        if (a.priority != b.priority)
            return a.priority > b.priority;
        return a.registrationOrder < b.registrationOrder;
    });
    return rules;
}
void LexerRegistry::validate() const {
    compiledRules();
}
bool LexerRegistry::hasCategory(const std::string &category) const {
    if (category == "$end")
        return true;
    return std::any_of(tokenRules_.begin(), tokenRules_.end(),
                       [&](const auto &e) {
                           return e.category == category && e.disposition == MatchDisposition::Emit;
                       });
}
std::vector<std::string> LexerRegistry::validationWarnings() const {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < tokenRules_.size(); ++i)
        for (std::size_t j = i + 1; j < tokenRules_.size(); ++j) {
            auto &a = tokenRules_[i];
            auto &b = tokenRules_[j];
            if (a.form != RuleForm::Function && a.form == b.form && a.expression == b.expression &&
                a.mode == b.mode && a.category != b.category)
                out.push_back("Overlapping lexical rules: " + a.id + " and " + b.id);
        }
    return out;
}
Lexer::Lexer(const LexerRegistry &r) : registry_(r) {
}
std::vector<token::Token> Lexer::tokenize(const std::string &s) {
    return tokenize(s, std::string{});
}
std::vector<token::Token> Lexer::tokenize(const std::string &s, std::string f) {
    return tokenize(s, diagnostics::SourceLocation{std::move(f), 0, 1, 1});
}
std::vector<token::Token> Lexer::tokenize(const std::string &s, diagnostics::SourceLocation loc) {
    if (registry_.activeScans_)
        config("Recursive scan of the same lexer registry");
    ++registry_.activeScans_;
    struct Guard {
        std::size_t &active;
        ~Guard() {
            --active;
        }
    } guard{registry_.activeScans_};
    const auto rules = registry_.compiledRules();
    // Use bounded, per-scan suffix caches only for expensive failed lookahead.
    // Ordinary successful matches continue to use the forward NFA simulation.
    constexpr std::size_t cacheBudget = 32 * 1024 * 1024 / sizeof(std::size_t);
    constexpr std::size_t workBudget = 32 * 1024 * 1024;
    std::size_t cachedPositions = 0;
    std::vector<RegexLookahead> lookahead(rules.size());
    auto policy = registry_.policy_;
    std::vector<token::Token> tokens;
    std::vector<std::string> modes{"DEFAULT"};
    std::size_t index = 0;
    if (loc.line < 1 || loc.column < 1 || s.size() > std::numeric_limits<std::size_t>::max() - loc.offset)
        config("Invalid source origin");
    auto fail = [&](std::string code, std::string message, diagnostics::SourceLocation begin) {
        throw diagnostics::DiagnosticException({diagnostics::DiagnosticSeverity::Error,
                                                std::move(message),
                                                {std::move(begin), loc},
                                                std::move(code)});
    };
    while (index < s.size()) {
        std::string_view remaining{s.data() + index, s.size() - index};
        const Entry *winner = nullptr;
        Match best;
        auto begin = loc;
        for (std::size_t ruleIndex = 0; ruleIndex < rules.size(); ++ruleIndex) {
            const auto &e = rules[ruleIndex];
            if (e.mode != modes.back())
                continue;
            Match m;
            try {
                if (const auto *regex = e.fn.target<RegexRecognizer>()) {
                    auto &cache = lookahead[ruleIndex];
                    std::size_t length = 0;
                    if (!cache.lengths.empty()) {
                        length = cache.lengths[index - cache.start];
                    } else {
                        std::size_t examined;
                        length = regex->automaton->match(remaining, examined);
                        if (examined - length >= 256 && examined >= remaining.size() / 4 &&
                            remaining.size() <= cacheBudget - cachedPositions &&
                            remaining.size() <= workBudget / regex->automaton->states.size()) {
                            cache.start = index;
                            cache.lengths = regex->automaton->suffixMatches(remaining);
                            cachedPositions += cache.lengths.size();
                        }
                    }
                    if (length)
                        m = matched(length);
                } else {
                    m = e.fn(remaining);
                }
            } catch (const diagnostics::DiagnosticException &) {
                throw;
            } catch (const std::exception &ex) {
                fail("lexer.callback-error", e.id + ": " + ex.what(), begin);
            } catch (...) {
                fail("lexer.callback-error", e.id + ": unknown exception", begin);
            }
            if (!m)
                continue;
            if (!m->length || m->length > remaining.size() || m->kind == Kind::End || m->tag == "$end" ||
                m->kind < Kind::Identifier || m->kind > Kind::Custom ||
                m->disposition < MatchDisposition::Emit || m->disposition > MatchDisposition::Error)
                fail("lexer.invalid-rule-result", "Invalid result from rule " + e.id, begin);
            if (m->kind == Kind::Custom && m->tag.empty() && e.category.empty())
                fail("lexer.invalid-rule-result", "Missing custom category in " + e.id, begin);
            if (!e.category.empty()) {
                if (!m->tag.empty() && m->tag != e.category)
                    fail("lexer.invalid-rule-result", "Category mismatch in " + e.id, begin);
                m->kind = Kind::Custom;
                m->tag = e.category;
            }
            if (e.disposition == MatchDisposition::Error)
                m->disposition = MatchDisposition::Error;
            if (e.disposition == MatchDisposition::Skip && m->disposition != MatchDisposition::Error)
                m->disposition = MatchDisposition::Skip;
            const auto rank = [](const Entry &rule, const TokenRuleMatch &match) {
                return std::tuple{match.length, rule.priority, rule.form == RuleForm::Literal};
            };
            const bool better =
                !best || rank(e, *m) > rank(*winner, *best) ||
                (rank(e, *m) == rank(*winner, *best) && e.registrationOrder < winner->registrationOrder);
            if (better) {
                best = std::move(m);
                winner = &e;
            }
            if (policy == SelectionPolicy::LegacyOrder)
                break;
        }
        auto advanceLocation = [&](char byte) {
            ++loc.offset;
            if (byte == '\n') {
                if (loc.line == std::numeric_limits<int>::max())
                    config("Source line overflow");
                ++loc.line;
                loc.column = 1;
            } else {
                if (loc.column == std::numeric_limits<int>::max())
                    config("Source column overflow");
                ++loc.column;
            }
        };
        if (!best) {
            advanceLocation(remaining.front());
            fail("lexer.unexpected-character",
                 "Unexpected character at line " + std::to_string(begin.line) + ", column " +
                     std::to_string(begin.column),
                 begin);
        }
        const auto consumed = remaining.substr(0, best->length);
        for (char byte : consumed)
            advanceLocation(byte);
        index += consumed.size();
        std::string raw;
        if (best->disposition == MatchDisposition::Emit)
            raw = consumed;
        if (best->disposition == MatchDisposition::Error)
            fail(best->code.empty() ? "lexer.recognition-error" : best->code,
                 best->message.empty() ? "Recognition failed in " + winner->id : best->message, begin);
        if (best->disposition == MatchDisposition::Emit) {
            if (best->text.empty() && best->kind != Kind::String && !best->preserveEmptyText)
                best->text = raw;
            tokens.push_back({best->kind,
                              std::move(best->text),
                              std::move(best->suffix),
                              {begin, loc},
                              begin.line,
                              begin.column,
                              std::move(best->tag),
                              std::move(raw)});
        }
        switch (winner->transition) {
        case ModeTransition::None:
            break;
        case ModeTransition::Push:
            modes.push_back(winner->target);
            break;
        case ModeTransition::Switch:
            modes.back() = winner->target;
            break;
        case ModeTransition::Pop:
            if (modes.size() == 1)
                fail("lexer.mode-underflow", "Cannot pop initial mode", begin);
            modes.pop_back();
            break;
        }
    }
    if (modes.size() != 1 || modes.back() != "DEFAULT")
        fail("lexer.unclosed-mode", "Unclosed lexical mode", loc);
    tokens.push_back({Kind::End, "", "", {loc, loc}, loc.line, loc.column});
    return tokens;
}
} // namespace novac::lexer
