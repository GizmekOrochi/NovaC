#pragma once
#include "Parser.hpp"
#include <set>
#include <memory>
#include <type_traits>
#include <utility>

namespace novac::parser {
// Descriptors are owned by the generated callbacks; no separate parsing engine.
struct GrammarSymbol {
    enum class Form { Terminal, Nonterminal };
    Form form;
    std::string name;
    std::string capture;
    std::optional<std::type_index> captureType;
    bool operator==(const GrammarSymbol &) const = default;
    static GrammarSymbol terminal(std::string name, std::string capture = {}) {
        return {Form::Terminal, std::move(name), std::move(capture), typeid(token::Token)};
    }
    static GrammarSymbol nonterminal(std::string name, std::string capture = {}, std::optional<std::type_index> type = {}) {
        return {Form::Nonterminal, std::move(name), std::move(capture), type};
    }
};
using Captures = std::unordered_map<std::string, SemanticValue>;
// Copies retain the identity of an action, but assigning a new callable creates
// a new identity. Opaque native callable bodies cannot be compared by value.
class GrammarAction {
  public:
    GrammarAction() = default;
    GrammarAction(std::nullptr_t) {
    }

    template <class F>
        requires(!std::is_same_v<std::remove_cvref_t<F>, GrammarAction> && std::is_invocable_r_v<SemanticValue, F &, const Captures &>)
    GrammarAction(F &&fn) : fn_(std::forward<F>(fn)), identity_(std::make_shared<const int>(0)) {
        using Result = std::decay_t<std::invoke_result_t<F &, const Captures &>>;
        if constexpr (!std::is_same_v<Result, SemanticValue>)
            resultType_ = typeid(Result);
    }

    const std::optional<std::type_index> &resultType() const noexcept {
        return resultType_;
    }

    explicit operator bool() const noexcept {
        return static_cast<bool>(fn_);
    }
    SemanticValue operator()(const Captures &captures) const {
        return fn_(captures);
    }
    bool operator==(const GrammarAction &other) const noexcept {
        return identity_ == other.identity_;
    }

  private:
    std::function<SemanticValue(const Captures &)> fn_;
    std::shared_ptr<const int> identity_;
    std::optional<std::type_index> resultType_;
};

struct Production {
    std::string id, domain;
    std::vector<GrammarSymbol> symbols;
    GrammarAction action;
    enum class Operator { None, Prefix, Infix, Postfix } op{Operator::None};
    int precedence{};
    Associativity associativity{Associativity::Left};
    std::optional<diagnostics::SourceSpan> provenance{};
    bool operator==(const Production &) const = default;
};
struct Grammar {
    std::unordered_map<std::string, std::type_index> domains;
    std::set<std::string> terminals;
    std::vector<Production> productions;
    std::string start;
    bool operator==(const Grammar &) const = default;
    template <class T> void domain(std::string name) {
        auto [it, ok] = domains.emplace(std::move(name), typeid(T));
        if (!ok && it->second != typeid(T))
            throw std::runtime_error("Conflicting grammar domain");
    }
    /** Merge this contribution with the installed grammar and recompile atomically. */
    void install(ParserRegistry &registry) const;
    /** Replace the complete declarative grammar, preserving unrelated manual rules. */
    void replaceIn(ParserRegistry &registry) const;
    void merge(const Grammar &other);
    void removeProduction(const std::string &id);
    void replaceProduction(const std::string &id, Production production);
};
} // namespace novac::parser
