#include "novac/engine/syntax/Parser.hpp"

#include <stdexcept>
#include <algorithm>
#include <climits>
#include <utility>

namespace novac::parser {

namespace {
[[noreturn]] void parseError(std::string code, std::string message, const token::Token &token) {
    throw diagnostics::DiagnosticException(
        {diagnostics::DiagnosticSeverity::Error, std::move(message), token.span, std::move(code)});
}
std::string category(const std::string &name) {
    return "\x1f" + name;
}
std::string category(const token::Token &t) {
    return category(t.kind == token::Kind::End ? "$end" : t.tag);
}
std::vector<std::string> dispatchKeys(const token::Token &t, const std::string &legacyKey) {
    std::vector<std::string> keys{category(t)};
    if (t.kind != token::Kind::Custom) {
        keys.push_back(legacyKey);
        if (t.text != legacyKey)
            keys.push_back(t.text);
    }
    return keys;
}
ValueParseFn withProgress(ValueParseFn fn, std::string domain, bool allowEmpty = false) {
    return [fn = std::move(fn), domain = std::move(domain), allowEmpty](ParserContext &c) -> ParseResult {
        const auto start = c.position();
        const auto token = c.cur();
        auto result = fn(c);
        if (result && c.position() == start && !allowEmpty)
            parseError("parser.no-progress", "Rule did not consume input in " + domain, token);
        return result;
    };
}
ValueParseFn adapt(ParseFn fn) {
    return [fn = std::move(fn)](ParserContext &c) -> ParseResult {
        const auto start = c.position();
        const auto token = c.cur();
        auto node = fn(c);
        if (node && start == c.position() && !c.end())
            parseError("parser.no-progress", "Legacy rule did not consume input", token);
        if (!node)
            return std::nullopt;
        return SemanticValue{std::move(node)};
    };
}
void precedenceCheck(int p) {
    if (p < 0 || p == INT_MAX)
        throw std::runtime_error("Invalid operator precedence");
}
void verify(const SemanticValue &v, const ParseDomain &d, const std::string &name, const token::Token &t) {
    if (!v.has_value() || std::type_index(v.type()) != d.resultType ||
        (v.type() == typeid(ast::NodePtr) && !std::any_cast<const ast::NodePtr &>(v)))
        parseError("parser.result-type",
                   "Invalid result in domain '" + name + "': expected " + d.resultType.name() + ", got " +
                       v.type().name(),
                   t);
}
} // namespace

ParserRegistry::ParserRegistry(registry::DuplicatePolicy duplicatePolicy)
    : domains_{}, duplicatePolicy_{duplicatePolicy} {
}

ParserRegistry::ParserRegistry(const ParserRegistry &other)
    : generatedRules_(other.generatedRules_), grammar_(other.grammar_), depthLimit_(other.depthLimit_),
      domains_(other.domains_), duplicatePolicy_(other.duplicatePolicy_) {
}

ParserRegistry &ParserRegistry::operator=(ParserRegistry other) {
    ensureMutable();
    using std::swap;
    swap(generatedRules_, other.generatedRules_);
    swap(grammar_, other.grammar_);
    swap(depthLimit_, other.depthLimit_);
    swap(domains_, other.domains_);
    swap(duplicatePolicy_, other.duplicatePolicy_);
    return *this;
}

registry::RegisterStatus ParserRegistry::rule(std::string domain, std::string key, ParseFn fn) {
    if (domain.empty()) {
        throw std::runtime_error("ParserRegistry::rule: domain cannot be empty");
    }

    if (key.empty()) {
        throw std::runtime_error("ParserRegistry::rule: key cannot be empty");
    }

    if (!fn) {
        throw std::runtime_error("ParserRegistry::rule: parse function cannot be empty");
    }

    return registry::registerEntry(legacyDomain(domain).rules, std::move(key), adapt(std::move(fn)),
                                   duplicatePolicy_, "ParserRegistry::rule");
}

registry::RegisterStatus ParserRegistry::rule(const ids::ParseDomain &domain, std::string key, ParseFn fn) {
    return rule(domain.value, std::move(key), std::move(fn));
}

registry::RegisterStatus ParserRegistry::fallback(std::string domain, ParseFn fn) {
    if (domain.empty()) {
        throw std::runtime_error("ParserRegistry::fallback: domain cannot be empty");
    }

    if (!fn) {
        throw std::runtime_error("ParserRegistry::fallback: parse function cannot be empty");
    }

    legacyDomain(domain).fallbacks.push_back(adapt(std::move(fn)));

    return registry::RegisterStatus::Inserted;
}

registry::RegisterStatus ParserRegistry::fallback(const ids::ParseDomain &domain, ParseFn fn) {
    return fallback(domain.value, std::move(fn));
}

registry::RegisterStatus ParserRegistry::prefix(std::string domain, std::string key, PrefixFn fn) {
    if (domain.empty()) {
        throw std::runtime_error("ParserRegistry::prefix: domain cannot be empty");
    }

    if (key.empty()) {
        throw std::runtime_error("ParserRegistry::prefix: key cannot be empty");
    }

    if (!fn) {
        throw std::runtime_error("ParserRegistry::prefix: prefix function cannot be empty");
    }

    return registry::registerEntry(legacyDomain(domain).prefixes, std::move(key), adapt(std::move(fn)),
                                   duplicatePolicy_, "ParserRegistry::prefix");
}

registry::RegisterStatus ParserRegistry::prefix(const ids::ParseDomain &domain, std::string key,
                                                PrefixFn fn) {
    return prefix(domain.value, std::move(key), std::move(fn));
}

registry::RegisterStatus ParserRegistry::prefixFallback(std::string domain, std::string key, PrefixFn fn) {
    if (domain.empty()) {
        throw std::runtime_error("ParserRegistry::prefixFallback: domain cannot be empty");
    }

    if (key.empty()) {
        throw std::runtime_error("ParserRegistry::prefixFallback: key cannot be empty");
    }

    if (!fn) {
        throw std::runtime_error("ParserRegistry::prefixFallback: prefix function cannot be empty");
    }

    legacyDomain(domain).prefixFallbacks[std::move(key)].push_back(adapt(std::move(fn)));
    return registry::RegisterStatus::Inserted;
}

registry::RegisterStatus ParserRegistry::prefixFallback(const ids::ParseDomain &domain, std::string key,
                                                        PrefixFn fn) {
    return prefixFallback(domain.value, std::move(key), std::move(fn));
}

registry::RegisterStatus ParserRegistry::infix(std::string domain, std::string op, int precedence,
                                               InfixFn fn) {
    return infix(std::move(domain), std::move(op), precedence, Associativity::Left, std::move(fn));
}

registry::RegisterStatus ParserRegistry::infix(std::string domain, std::string op, int precedence,
                                               Associativity associativity, InfixFn fn) {
    if (domain.empty()) {
        throw std::runtime_error("ParserRegistry::infix: domain cannot be empty");
    }

    if (op.empty()) {
        throw std::runtime_error("ParserRegistry::infix: operator cannot be empty");
    }

    if (!fn) {
        throw std::runtime_error("ParserRegistry::infix: infix function cannot be empty");
    }

    precedenceCheck(precedence);
    if (associativity != Associativity::Left && associativity != Associativity::Right &&
        associativity != Associativity::None)
        throw std::runtime_error("Invalid operator associativity");
    return registry::registerEntry(
        legacyDomain(domain).infixes, std::move(op),
        InfixRule{precedence, associativity,
                  [fn = std::move(fn)](auto &c, auto a, const auto &t, auto b) -> SemanticValue {
                      return fn(c, semanticAs<ast::NodePtr>(std::move(a)), t,
                                semanticAs<ast::NodePtr>(std::move(b)));
                  }},
        duplicatePolicy_, "ParserRegistry::infix");
}

registry::RegisterStatus ParserRegistry::infix(const ids::ParseDomain &domain, std::string op, int precedence,
                                               InfixFn fn) {
    return infix(domain.value, std::move(op), precedence, std::move(fn));
}

registry::RegisterStatus ParserRegistry::infix(const ids::ParseDomain &domain, std::string op, int precedence,
                                               Associativity associativity, InfixFn fn) {
    return infix(domain.value, std::move(op), precedence, associativity, std::move(fn));
}

registry::RegisterStatus ParserRegistry::postfix(std::string domain, std::string op, int precedence,
                                                 PostfixFn fn) {
    if (domain.empty()) {
        throw std::runtime_error("ParserRegistry::postfix: domain cannot be empty");
    }

    if (op.empty()) {
        throw std::runtime_error("ParserRegistry::postfix: operator cannot be empty");
    }

    if (!fn) {
        throw std::runtime_error("ParserRegistry::postfix: postfix function cannot be empty");
    }

    precedenceCheck(precedence);
    return registry::registerEntry(
        legacyDomain(domain).postfixes, std::move(op),
        PostfixRule{precedence,
                    [fn = std::move(fn)](auto &c, auto a, const auto &t) -> SemanticValue {
                        return fn(c, semanticAs<ast::NodePtr>(std::move(a)), t);
                    }},
        duplicatePolicy_, "ParserRegistry::postfix");
}

registry::RegisterStatus ParserRegistry::postfix(const ids::ParseDomain &domain, std::string op,
                                                 int precedence, PostfixFn fn) {
    return postfix(domain.value, std::move(op), precedence, std::move(fn));
}

void ParserRegistry::ensureNotGenerated(const std::string &domain, const std::string &key,
                                        GeneratedPhase phase) const {
    for (const auto &rule : generatedRules_) {
        if (rule.domain == domain && rule.key == key && rule.phase == phase)
            throw std::runtime_error("Rule belongs to declarative grammar: " + domain);
    }
}

void ParserRegistry::clearGeneratedRules() {
    ensureMutable();
    for (const auto &rule : generatedRules_) {
        auto &domain = domains_.at(rule.domain);
        switch (rule.phase) {
        case GeneratedPhase::Direct:
            domain.rules.erase(rule.key);
            domain.epsilon.erase(rule.key);
            break;
        case GeneratedPhase::Prefix:
            domain.prefixes.erase(rule.key);
            break;
        case GeneratedPhase::Infix:
            domain.infixes.erase(rule.key);
            break;
        case GeneratedPhase::Postfix:
            domain.postfixes.erase(rule.key);
            break;
        }
    }
    generatedRules_.clear();
}

void ParserRegistry::rememberGeneratedRule(std::string domain, std::string key, GeneratedPhase phase) {
    generatedRules_.push_back({std::move(domain), category(key), phase});
}

void ParserRegistry::ensureMutable() const {
    if (activeParses_)
        throw std::runtime_error("Mutation during parsing");
}
ParseDomain &ParserRegistry::legacyDomain(const std::string &name) {
    ensureMutable();
    auto &d = domains_[name];
    if (d.resultType != typeid(ast::NodePtr))
        throw std::runtime_error("Legacy rule in non-AST domain: " + name);
    return d;
}
ParseDomain &ParserRegistry::genericDomain(const std::string &name) {
    ensureMutable();
    auto it = domains_.find(name);
    if (it == domains_.end() || !it->second.generic)
        throw std::runtime_error("Undeclared generic domain: " + name);
    return it->second;
}
void ParserRegistry::declareDomain(std::string name, std::type_index type) {
    ensureMutable();
    if (name.empty() || type == typeid(void))
        throw std::runtime_error("Invalid domain declaration");
    auto [it, inserted] = domains_.try_emplace(name);
    if (!inserted && it->second.resultType != type)
        throw std::runtime_error("Conflicting domain type: " + name);
    it->second.resultType = type;
    it->second.generic = true;
}
registry::RegisterStatus ParserRegistry::valueRule(std::string d, ids::TokenKind k, ValueParseFn fn,
                                                   bool epsilon) {
    if (!fn || k.value.empty())
        throw std::runtime_error("Invalid value rule");
    auto &domain = genericDomain(d);
    auto key = category(k.value);
    ensureNotGenerated(d, key, GeneratedPhase::Direct);
    if (domain.prefixes.contains(key))
        throw std::runtime_error("Direct/prefix collision");
    auto status = registry::registerEntry(domain.rules, key, withProgress(std::move(fn), d, epsilon),
                                          duplicatePolicy_, "valueRule");
    if (status != registry::RegisterStatus::Ignored) {
        if (epsilon)
            domain.epsilon.insert(key);
        else
            domain.epsilon.erase(key);
    }
    return status;
}
registry::RegisterStatus ParserRegistry::valuePrefix(std::string d, ids::TokenKind k, ValuePrefixFn fn) {
    if (!fn || k.value.empty())
        throw std::runtime_error("Invalid value prefix");
    auto &domain = genericDomain(d);
    auto key = category(k.value);
    ensureNotGenerated(d, key, GeneratedPhase::Prefix);
    if (domain.rules.contains(key))
        throw std::runtime_error("Direct/prefix collision");
    return registry::registerEntry(domain.prefixes, key, withProgress(std::move(fn), d), duplicatePolicy_,
                                   "valuePrefix");
}
registry::RegisterStatus ParserRegistry::valuePrefixFallback(std::string d, ids::TokenKind k,
                                                             ValuePrefixFn fn) {
    if (!fn || k.value.empty())
        throw std::runtime_error("Invalid value prefix fallback");
    genericDomain(d).prefixFallbacks[category(k.value)].push_back(withProgress(std::move(fn), d));
    return registry::RegisterStatus::Inserted;
}
registry::RegisterStatus ParserRegistry::valueFallback(std::string d, ValueParseFn fn) {
    if (!fn)
        throw std::runtime_error("Invalid value fallback");
    genericDomain(d).fallbacks.push_back(withProgress(std::move(fn), d));
    return registry::RegisterStatus::Inserted;
}
registry::RegisterStatus ParserRegistry::valueInfix(std::string d, ids::TokenKind k, int p, Associativity a,
                                                    ValueInfixFn fn) {
    precedenceCheck(p);
    if (!fn || k.value.empty() ||
        (a != Associativity::Left && a != Associativity::Right && a != Associativity::None))
        throw std::runtime_error("Invalid value infix");
    auto &domain = genericDomain(d);
    auto key = category(k.value);
    ensureNotGenerated(d, key, GeneratedPhase::Infix);
    if (domain.postfixes.contains(key))
        throw std::runtime_error("Infix/postfix collision");
    for (const auto &[other, rule] : domain.infixes)
        if (other != key && rule.precedence == p && rule.associativity != a)
            throw std::runtime_error("Mixed associativity");
    return registry::registerEntry(domain.infixes, key, InfixRule{p, a, std::move(fn)}, duplicatePolicy_,
                                   "valueInfix");
}
registry::RegisterStatus ParserRegistry::valuePostfix(std::string d, ids::TokenKind k, int p,
                                                      ValuePostfixFn fn) {
    precedenceCheck(p);
    if (!fn || k.value.empty())
        throw std::runtime_error("Invalid value postfix");
    auto &domain = genericDomain(d);
    auto key = category(k.value);
    ensureNotGenerated(d, key, GeneratedPhase::Postfix);
    if (domain.infixes.contains(key))
        throw std::runtime_error("Infix/postfix collision");
    return registry::registerEntry(domain.postfixes, key, PostfixRule{p, std::move(fn)}, duplicatePolicy_,
                                   "valuePostfix");
}

bool ParserRegistry::hasEntry(const std::string &name) const {
    const auto it = domains_.find(name);
    if (it == domains_.end())
        return false;
    const auto &domain = it->second;
    return !domain.rules.empty() || !domain.prefixes.empty() ||
           !domain.prefixFallbacks.empty() || !domain.fallbacks.empty();
}

SemanticValue ParserRegistry::parseValue(ParserContext &c, const std::string &name, int min) const {
    if (&c.registry_ != this)
        parseError("parser.invalid-context", "Context belongs to a different registry", c.cur());
    if (min < 0)
        parseError("parser.invalid-precedence", "Negative binding power", c.cur());
    if (activeParses_ >= depthLimit_)
        parseError("parser.depth-limit", "Parser session depth limit exceeded", c.cur());
    ++activeParses_;
    struct Session {
        std::size_t &active;
        ~Session() {
            --active;
        }
    } session{activeParses_};
    auto it = domains_.find(name);
    if (it == domains_.end())
        parseError("parser.unknown-domain", "Unknown domain '" + name + "'", c.cur());
    auto frame = std::make_tuple(name, c.pos_, min);
    if (c.active_.size() >= depthLimit_)
        parseError("parser.depth-limit", "Parser depth limit exceeded", c.cur());
    if (std::any_of(c.active_.begin(), c.active_.end(), [&](const auto &active) {
            return std::get<0>(active) == name && std::get<1>(active) == c.pos_;
        }))
        parseError("parser.recursion", "Recursion without progress: " + name, c.cur());
    c.active_.push_back(frame);
    struct Pop {
        decltype(c.active_) &stack;
        ~Pop() {
            stack.pop_back();
        }
    } pop{c.active_};
    const auto &d = it->second;
    const auto start = c.pos_;
    const auto t = c.cur();
    const auto keys = dispatchKeys(t, tokenKey(t));
    auto accept = [&](ParseResult result) -> SemanticValue {
        if (!result)
            parseError("parser.rejected-rule", "Selected rule rejected in " + name, t);
        verify(*result, d, name, t);
        return std::move(*result);
    };
    try {
        for (const auto &k : keys) {
            auto rule = d.rules.find(k);
            if (rule != d.rules.end())
                return accept(rule->second(c));
        }
        if (auto v = parsePratt(c, name, d, min))
            return accept(std::move(v));
        for (const auto &fn : d.fallbacks) {
            if (auto v = fn(c))
                return accept(std::move(v));
            c.pos_ = start;
        }
    } catch (const diagnostics::DiagnosticException &) {
        throw;
    } catch (const std::bad_any_cast &) {
        parseError("parser.result-type", "Semantic type mismatch in " + name, t);
    } catch (const std::exception &e) {
        if (!d.generic)
            throw;
        parseError("parser.callback-error", "Callback in " + name + ": " + e.what(), t);
    } catch (...) {
        if (!d.generic)
            throw;
        parseError("parser.callback-error", "Unknown callback exception in " + name, t);
    }
    parseError("parser.no-rule", "No rule matched domain '" + name + "'", t);
}
ast::NodePtr ParserRegistry::parse(ParserContext &c, const std::string &d, int min) const {
    return semanticAs<ast::NodePtr>(parseValue(c, d, min));
}
ast::NodePtr ParserRegistry::parse(ParserContext &c, const ids::ParseDomain &d, int min) const {
    return parse(c, d.value, min);
}
ParseResult ParserRegistry::parsePratt(ParserContext &c, const std::string &name, const ParseDomain &d,
                                       int min) const {
    auto t = c.cur();
    const auto keys = dispatchKeys(t, tokenKey(t));
    auto start = c.pos_;
    ParseResult left;
    for (const auto &k : keys) {
        auto it = d.prefixFallbacks.find(k);
        if (it == d.prefixFallbacks.end())
            continue;
        for (const auto &fn : it->second) {
            left = fn(c);
            if (left)
                break;
            c.pos_ = start;
        }
        if (left)
            break;
    }
    if (!left)
        for (const auto &k : keys) {
            auto it = d.prefixes.find(k);
            if (it == d.prefixes.end())
                continue;
            left = it->second(c);
            if (!left)
                parseError("parser.rejected-rule", "Selected prefix rejected", t);
            break;
        }
    if (!left)
        return std::nullopt;
    verify(*left, d, name, t);
    std::unordered_set<int> nonassoc;
    while (!c.end()) {
        auto op = c.cur();
        auto k = category(op);
        auto post = d.postfixes.find(k);
        auto in = d.infixes.find(k);
        // A category-specific operator takes precedence over either historical
        // spelling rule. For legacy spelling collisions, retain postfix first.
        if (post == d.postfixes.end() && in == d.infixes.end() && op.kind != token::Kind::Custom) {
            post = d.postfixes.find(op.text);
            in = d.infixes.find(op.text);
        }
        if (post != d.postfixes.end() && post->second.precedence >= min) {
            c.advance();
            left = post->second.fn(c, std::move(*left), op);
            verify(*left, d, name, op);
            continue;
        }
        if (in == d.infixes.end() || in->second.precedence < min)
            break;
        const auto &rule = in->second;
        if (nonassoc.contains(rule.precedence))
            parseError("parser.non-associative", "Non-associative operator chain", op);
        if (rule.associativity == Associativity::None)
            nonassoc.insert(rule.precedence);
        c.advance();
        auto right = parseValue(c, name, rule.precedence + (rule.associativity != Associativity::Right));
        left = rule.fn(c, std::move(*left), op, std::move(right));
        verify(*left, d, name, op);
    }
    return left;
}

std::string ParserRegistry::tokenKey(const token::Token &token) {
    if (!token.tag.empty()) {
        return token.tag;
    }

    if (token.kind == token::Kind::Integer) {
        return "$int";
    }

    if (token.kind == token::Kind::Float) {
        return "$float";
    }

    if (token.kind == token::Kind::String) {
        return "$string";
    }

    if (token.kind == token::Kind::Identifier) {
        return "$identifier";
    }

    if (token.kind == token::Kind::Keyword) {
        return "$keyword";
    }

    if (token.kind == token::Kind::End) {
        return "$end";
    }

    return token.text;
}

ParserContext::ParserContext(std::vector<token::Token> tokens, const ParserRegistry &registry)
    : tokens_{std::move(tokens)}, pos_{}, registry_{registry} {
    for (std::size_t i = 0; i + 1 < tokens_.size(); ++i)
        if (tokens_[i].kind == token::Kind::End)
            parseError("parser.invalid-stream", "EOF before end of stream", tokens_[i]);
    for (const auto &token : tokens_) {
        if (token.kind < token::Kind::Identifier || token.kind > token::Kind::Custom)
            parseError("parser.invalid-stream", "Invalid token kind", token);
        if (token.kind != token::Kind::End && token.tag == "$end")
            parseError("parser.invalid-stream", "Reserved EOF category", token);
        if (token.kind == token::Kind::Custom && token.tag.empty())
            parseError("parser.invalid-stream", "Custom token without category", token);
        if (token.kind == token::Kind::End &&
            (!token.text.empty() || !token.rawText.empty() || !token.suffix.empty() ||
             (!token.tag.empty() && token.tag != "$end") || token.span.begin != token.span.end))
            parseError("parser.invalid-stream", "Malformed EOF", token);
    }
    if (tokens_.empty()) {
        tokens_.push_back({token::Kind::End, "", "", {}, 1, 1});
        return;
    }

    if (tokens_.back().kind != token::Kind::End) {
        const token::Token &last{tokens_.back()};

        auto end = last.span.end;
        tokens_.push_back({token::Kind::End, "", "", {end, end}, end.line, end.column});
    }
}

const token::Token &ParserContext::cur() const {
    return tokens_[pos_];
}

const token::Token &ParserContext::peek(std::size_t offset) const {
    if (offset >= tokens_.size() - pos_)
        return tokens_.back();
    const std::size_t index{pos_ + offset};

    if (index >= tokens_.size()) {
        return tokens_.back();
    }

    return tokens_[index];
}

bool ParserContext::end() const {
    return cur().kind == token::Kind::End;
}

bool ParserContext::check(const std::string &value) const {
    return cur().text == value;
}

const token::Token &ParserContext::advance() {
    if (end()) {
        return cur();
    }

    const token::Token &current{tokens_[pos_]};
    ++pos_;
    return current;
}

const token::Token &ParserContext::consume(const std::string &value) {
    if (!check(value)) {
        parseError("parser.expected-token",
                   "ParserContext::consume: expected '" + value + "', got '" + cur().text + "' at line " +
                       std::to_string(cur().line) + ", column " + std::to_string(cur().column),
                   cur());
    }

    return advance();
}

const token::Token &ParserContext::consumeKind(token::Kind kind) {
    if (cur().kind != kind) {
        parseError("parser.unexpected-token",
                   "ParserContext::consumeKind: unexpected token '" + cur().text + "' at line " +
                       std::to_string(cur().line) + ", column " + std::to_string(cur().column),
                   cur());
    }

    return advance();
}

bool ParserContext::checkKind(const ids::TokenKind &k) const {
    return !k.value.empty() && (end() ? k.value == "$end" : cur().tag == k.value);
}
const token::Token &ParserContext::consumeKind(const ids::TokenKind &k) {
    if (!checkKind(k))
        parseError("parser.unexpected-token", "Expected category " + k.value, cur());
    return advance();
}
SemanticValue ParserContext::parseValue(const std::string &d, int min) {
    return registry_.parseValue(*this, d, min);
}
ast::NodePtr ParserContext::parse(const std::string &domain, int minPrecedence) {
    return registry_.parse(*this, domain, minPrecedence);
}

ast::NodePtr ParserContext::parse(const ids::ParseDomain &domain, int minPrecedence) {
    return parse(domain.value, minPrecedence);
}

Parser::Parser(const ParserRegistry &registry, std::string startDomain)
    : registry_{registry}, startDomain_{std::move(startDomain)} {
    if (startDomain_.empty()) {
        throw std::runtime_error("Parser::Parser: start domain cannot be empty");
    }
}

Parser::Parser(const ParserRegistry &registry, const ids::ParseDomain &startDomain)
    : Parser{registry, startDomain.value} {
}

SemanticValue Parser::parseValue(std::vector<token::Token> tokens) const {
    ParserContext context{std::move(tokens), registry_};
    SemanticValue root{context.parseValue(startDomain_)};

    if (!context.end()) {
        parseError("parser.trailing-token",
                   "Parser::parse: unexpected token '" + context.cur().text + "' after complete parse",
                   context.cur());
    }

    return root;
}

SemanticValue Parser::parsePartialValue(std::vector<token::Token> tokens) const {
    ParserContext context{std::move(tokens), registry_};

    return context.parseValue(startDomain_);
}

ast::NodePtr Parser::parse(std::vector<token::Token> tokens) const {
    return semanticAs<ast::NodePtr>(parseValue(std::move(tokens)));
}
ast::NodePtr Parser::parsePartial(std::vector<token::Token> tokens) const {
    return semanticAs<ast::NodePtr>(parsePartialValue(std::move(tokens)));
}

} // namespace novac::parser
