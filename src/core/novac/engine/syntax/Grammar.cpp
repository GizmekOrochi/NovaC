#include "novac/engine/syntax/Grammar.hpp"
#include <algorithm>
#include <climits>

namespace novac::parser {
namespace {
using Form = GrammarSymbol::Form;
using Op = Production::Operator;
using Set = std::set<std::string>;
[[noreturn]] void invalid(const std::string &msg) {
    throw std::runtime_error("Grammar: " + msg);
}
bool unionInto(Set &a, const Set &b) {
    auto n = a.size();
    a.insert(b.begin(), b.end());
    return n != a.size();
}
void capture(Captures &c, const GrammarSymbol &s, SemanticValue v) {
    if (s.capture.empty())
        return;
    if (s.captureType && v.type() != *s.captureType)
        invalid("Capture type mismatch: " + s.capture);
    c.emplace(s.capture, std::move(v));
}
SemanticValue invokeAction(const Production &production, const Captures &captures, std::type_index expected,
                           const diagnostics::SourceSpan &inputSpan) {
    auto fail = [&](std::string code, std::string message) -> SemanticValue {
        diagnostics::Diagnostic diagnostic{diagnostics::DiagnosticSeverity::Error,
                                           "Production '" + production.id + "' in domain '" +
                                               production.domain + "': " + message,
                                           inputSpan, std::move(code)};
        if (production.provenance)
            diagnostic.labels.push_back({*production.provenance, "Production declared here"});
        throw diagnostics::DiagnosticException(std::move(diagnostic));
    };
    try {
        auto value = production.action(captures);
        if (!value.has_value() || value.type() != expected)
            return fail("parser.result-type", "invalid semantic result");
        return value;
    } catch (const diagnostics::DiagnosticException &) {
        throw;
    } catch (const std::bad_any_cast &) {
        return fail("parser.result-type", "capture type mismatch");
    } catch (const std::exception &e) {
        return fail("parser.callback-error", e.what());
    } catch (...) {
        return fail("parser.callback-error", "unknown action exception");
    }
}
} // namespace
void Grammar::merge(const Grammar &other) {
    auto merged = *this;
    if (!other.start.empty()) {
        if (!merged.start.empty() && merged.start != other.start)
            invalid("Conflicting start domains");
        merged.start = other.start;
    }
    for (auto &[name, type] : other.domains) {
        auto [it, ok] = merged.domains.emplace(name, type);
        if (!ok && it->second != type)
            invalid("Conflicting domain type: " + name);
    }
    merged.terminals.insert(other.terminals.begin(), other.terminals.end());
    merged.productions.insert(merged.productions.end(), other.productions.begin(), other.productions.end());
    *this = std::move(merged);
}
void Grammar::removeProduction(const std::string &id) {
    auto it = std::find_if(productions.begin(), productions.end(), [&](auto &p) { return p.id == id; });
    if (it == productions.end())
        invalid("Unknown production: " + id);
    productions.erase(it);
}
void Grammar::replaceProduction(const std::string &id, Production p) {
    auto it = std::find_if(productions.begin(), productions.end(), [&](auto &p) { return p.id == id; });
    if (it == productions.end())
        invalid("Unknown production: " + id);
    if (p.domain != it->domain)
        invalid("Replacement changes domain: " + id);
    p.id = id;
    *it = std::move(p);
}
void Grammar::install(ParserRegistry &registry) const {
    registry.ensureMutable();
    Grammar combined;
    if (registry.grammar_)
        combined = *registry.grammar_;
    combined.merge(*this);
    combined.replaceIn(registry);
}

void Grammar::replaceIn(ParserRegistry &registry) const {
    if (!domains.contains(start))
        invalid("Unknown start domain");
    registry.ensureMutable();
    auto next = registry;
    next.clearGeneratedRules();
    const auto duplicatePolicy = next.duplicatePolicy_;
    next.duplicatePolicy_ = registry::DuplicatePolicy::Error;
    for (auto &[name, type] : domains)
        next.declareDomain(name, type);
    for (const auto &terminal : terminals)
        if (terminal.empty() || terminal == "$end")
            invalid("Invalid terminal declaration: " + terminal);
    std::unordered_map<std::string, Set> first, follow, edges;
    std::unordered_map<std::string, bool> nullable;
    Set pratt, ids;
    for (const auto &[name, type] : domains) {
        const auto &domain = next.domains_.at(name);
        if (!domain.prefixes.empty() || !domain.prefixFallbacks.empty() || !domain.infixes.empty() ||
            !domain.postfixes.empty())
            pratt.insert(name);
    }
    auto leading = [](const Production &p) { return p.op == Op::Infix || p.op == Op::Postfix; };
    for (auto &p : productions) {
        if (!domains.contains(p.domain) || !p.action || p.id.empty() || !ids.insert(p.id).second)
            invalid("Invalid production " + p.id);
        if (p.action.resultType() && *p.action.resultType() != domains.at(p.domain))
            invalid("Wrong action return type in " + p.id);
        if (p.op < Op::None || p.op > Op::Postfix)
            invalid("Invalid operator form in " + p.id);
        if (p.op == Op::Infix && p.associativity != Associativity::Left &&
            p.associativity != Associativity::Right && p.associativity != Associativity::None)
            invalid("Invalid associativity in " + p.id);
        Set names;
        for (auto &s : p.symbols) {
            if (s.form != Form::Terminal && s.form != Form::Nonterminal)
                invalid("Invalid symbol form in " + p.id);
            if (s.form == Form::Terminal) {
                if (s.name == "$end")
                    invalid("EOF is reserved for lookahead in " + p.id);
                if (!terminals.contains(s.name))
                    invalid("Unknown terminal " + s.name);
            } else if (!domains.contains(s.name))
                invalid("Unknown domain " + s.name);
            if (!s.capture.empty() && !names.insert(s.capture).second)
                invalid("Duplicate capture in " + p.id);
            if (s.captureType &&
                *s.captureType !=
                    (s.form == Form::Terminal ? std::type_index(typeid(token::Token)) : domains.at(s.name)))
                invalid("Wrong capture type in " + p.id);
        }
        if (p.op != Op::None) {
            pratt.insert(p.domain);
            if (p.precedence < 0 || p.precedence == INT_MAX)
                invalid("Invalid precedence in " + p.id);
        }
        auto self = [&](std::size_t n) {
            return p.symbols.size() > n && p.symbols[n].form == Form::Nonterminal &&
                   p.symbols[n].name == p.domain;
        };
        auto term = [&](std::size_t n) {
            return p.symbols.size() > n && p.symbols[n].form == Form::Terminal;
        };
        if (p.op == Op::Infix && !(p.symbols.size() == 3 && self(0) && term(1) && self(2)))
            invalid("Unsupported infix " + p.id);
        if (p.op == Op::Postfix && !(p.symbols.size() == 2 && self(0) && term(1)))
            invalid("Unsupported postfix " + p.id);
        if (p.op == Op::Prefix && !(p.symbols.size() == 2 && term(0) && self(1)))
            invalid("Unsupported prefix " + p.id);
    }
    auto sequenceFirst = [&](const std::vector<GrammarSymbol> &symbols, std::size_t from) {
        Set result;
        bool empty = true;
        for (std::size_t i = from; i < symbols.size(); ++i) {
            auto &s = symbols[i];
            if (s.form == Form::Terminal) {
                result.insert(s.name);
                empty = false;
                break;
            }
            unionInto(result, first[s.name]);
            if (!nullable[s.name]) {
                empty = false;
                break;
            }
        }
        return std::pair{result, empty};
    };
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto &p : productions) {
            if (leading(p))
                continue;
            auto [f, n] = sequenceFirst(p.symbols, 0);
            changed |= unionInto(first[p.domain], f);
            if (n && !nullable[p.domain]) {
                nullable[p.domain] = true;
                changed = true;
            }
        }
    }
    for (auto &p : productions) {
        if (leading(p))
            continue;
        for (auto &s : p.symbols) {
            if (s.form == Form::Terminal)
                break;
            edges[p.domain].insert(s.name);
            if (!nullable[s.name])
                break;
        }
    }
    // Detect cycles in the non-consuming dependency graph without using the
    // native call stack (grammar size is not bounded by the parse depth limit).
    Set active, done, orderedDomains;
    for (const auto &[domain, type] : domains) {
        orderedDomains.insert(domain);
        edges.try_emplace(domain);
    }
    struct Frame {
        std::string domain;
        Set::const_iterator next;
    };
    std::vector<Frame> stack;
    for (const auto &root : orderedDomains) {
        if (done.contains(root))
            continue;
        active.insert(root);
        stack.push_back({root, edges.at(root).begin()});
        while (!stack.empty()) {
            auto &frame = stack.back();
            if (frame.next == edges.at(frame.domain).end()) {
                active.erase(frame.domain);
                done.insert(frame.domain);
                stack.pop_back();
                continue;
            }
            const auto child = *frame.next++;
            if (done.contains(child))
                continue;
            if (!active.insert(child).second)
                invalid("Non-consuming recursion: " + frame.domain + " -> " + child);
            stack.push_back({child, edges.at(child).begin()});
        }
    }
    Set productive;
    changed = true;
    while (changed) {
        changed = false;
        for (const auto &production : productions) {
            if (std::all_of(production.symbols.begin(), production.symbols.end(),
                            [&](const GrammarSymbol &symbol) {
                                return symbol.form == Form::Terminal || productive.contains(symbol.name);
                            })) {
                changed |= productive.insert(production.domain).second;
            }
        }
    }
    for (const auto &[domain, type] : domains) {
        if (!productive.contains(domain))
            invalid("Unproductive domain: " + domain);
    }
    // Every declared domain may be selected as an explicit entry point.
    // EOF must therefore select its nullable production even outside the
    // default start domain. Internal callers still check subsequent tokens.
    for (const auto &[domain, type] : domains)
        follow[domain].insert("$end");
    changed = true;
    while (changed) {
        changed = false;
        for (auto &p : productions)
            for (std::size_t i = 0; i < p.symbols.size(); ++i) {
                auto &s = p.symbols[i];
                if (s.form == Form::Terminal)
                    continue;
                auto [f, n] = sequenceFirst(p.symbols, i + 1);
                changed |= unionInto(follow[s.name], f);
                if (n)
                    changed |= unionInto(follow[s.name], follow[p.domain]);
            }
    }
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> dispatched;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> operators;
    for (auto &p : productions) {
        const auto resultType = domains.at(p.domain);
        if (leading(p)) {
            auto key = p.symbols[1].name;
            const auto [previous, inserted] = operators[p.domain].emplace(key, p.id);
            if (!inserted)
                invalid("Conflicting operators " + previous->second + " and " + p.id);
            if (p.op == Op::Infix)
                next.valueInfix(p.domain, ids::TokenKind{key}, p.precedence, p.associativity,
                                [p, resultType](auto &, auto a, const auto &t, auto b) {
                                    Captures c;
                                    capture(c, p.symbols[0], std::move(a));
                                    capture(c, p.symbols[1], t);
                                    capture(c, p.symbols[2], std::move(b));
                                    return invokeAction(p, c, resultType, t.span);
                                });
            else
                next.valuePostfix(p.domain, ids::TokenKind{key}, p.precedence,
                                  [p, resultType](auto &, auto a, const auto &t) {
                                      Captures c;
                                      capture(c, p.symbols[0], std::move(a));
                                      capture(c, p.symbols[1], t);
                                      return invokeAction(p, c, resultType, t.span);
                                  });
            next.rememberGeneratedRule(p.domain, key,
                                       p.op == Op::Infix ? ParserRegistry::GeneratedPhase::Infix
                                                         : ParserRegistry::GeneratedPhase::Postfix);
            continue;
        }
        auto [keys, empty] = sequenceFirst(p.symbols, 0);
        if (empty) {
            if (pratt.contains(p.domain))
                invalid("Nullable Pratt atom " + p.id);
            unionInto(keys, follow[p.domain]);
            if (keys.empty())
                invalid("No FOLLOW for nullable production " + p.id);
        }
        if (keys.empty())
            invalid("No FIRST for " + p.id);
        for (auto &key : keys) {
            auto [it, ok] = dispatched[p.domain].emplace(key, p.id);
            if (!ok)
                invalid("Ambiguous productions " + it->second + " and " + p.id);
            ValueParseFn fn = [p, resultType](ParserContext &c) -> ParseResult {
                const auto inputSpan = c.cur().span;
                Captures captures;
                for (std::size_t i = 0; i < p.symbols.size(); ++i) {
                    auto &s = p.symbols[i];
                    if (s.form == Form::Terminal)
                        capture(captures, s, c.consumeKind(ids::TokenKind{s.name}));
                    else
                        capture(captures, s,
                                c.parseValue(s.name, p.op == Op::Prefix && i == 1 ? p.precedence : 0));
                }
                return invokeAction(p, captures, resultType, inputSpan);
            };
            if (pratt.contains(p.domain))
                next.valuePrefix(p.domain, ids::TokenKind{key}, fn);
            else
                next.valueRule(p.domain, ids::TokenKind{key}, fn, empty);
            next.rememberGeneratedRule(p.domain, key,
                                       pratt.contains(p.domain) ? ParserRegistry::GeneratedPhase::Prefix
                                                                : ParserRegistry::GeneratedPhase::Direct);
        }
    }
    next.duplicatePolicy_ = duplicatePolicy;
    next.grammar_ = std::make_shared<const Grammar>(*this);
    registry = std::move(next);
}
} // namespace novac::parser
