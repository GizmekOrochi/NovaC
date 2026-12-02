#include "novac/engine/EngineController.hpp"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace novac::controllers {
namespace {
// Callback-driven nested installation may be useful for legacy extensions, but
// the same feature may not reenter its own installer on the same engine.
thread_local std::vector<std::pair<const EngineController *, std::string>> activeInstallers;
class InstallerScope {
  public:
    InstallerScope(const EngineController &engine, const std::string &name) {
        const auto key = std::pair{&engine, name};
        if (std::find(activeInstallers.begin(), activeInstallers.end(), key) != activeInstallers.end())
            throw std::runtime_error("Recursive feature installer: " + name);
        activeInstallers.push_back(key);
    }
    ~InstallerScope() {
        activeInstallers.pop_back();
    }
    InstallerScope(const InstallerScope &) = delete;
    InstallerScope &operator=(const InstallerScope &) = delete;
};
} // namespace

EngineFeature::EngineFeature(std::string name)
    : name_{std::move(name)}, version_{"0.1.0"}, description_{}, capabilities_{}, requiredCapabilities_{},
      conflicts_{}, installers_{} {
    if (name_.empty()) {
        throw std::runtime_error("EngineFeature::EngineFeature: feature name cannot be empty");
    }
}

EngineFeature::EngineFeature(const EngineFeature &other)
    : name_(other.name_), version_(other.version_), description_(other.description_),
      capabilities_(other.capabilities_), requiredCapabilities_(other.requiredCapabilities_),
      conflicts_(other.conflicts_), installers_(other.installers_), dependencies_(other.dependencies_),
      identity_(other.identity()), lexical_(other.lexical_), grammar_(other.grammar_),
      observedGrammar_(other.observedGrammar_), observedLexical_(other.observedLexical_) {
}

EngineFeature &EngineFeature::operator=(const EngineFeature &other) {
    if (this == &other)
        return *this;
    EngineFeature copy(other);
    using std::swap;
    swap(name_, copy.name_);
    swap(version_, copy.version_);
    swap(description_, copy.description_);
    swap(capabilities_, copy.capabilities_);
    swap(requiredCapabilities_, copy.requiredCapabilities_);
    swap(conflicts_, copy.conflicts_);
    swap(installers_, copy.installers_);
    swap(dependencies_, copy.dependencies_);
    swap(identity_, copy.identity_);
    swap(lexical_, copy.lexical_);
    swap(grammar_, copy.grammar_);
    swap(observedGrammar_, copy.observedGrammar_);
    swap(observedLexical_, copy.observedLexical_);
    return *this;
}

std::shared_ptr<const int> EngineFeature::identity() const {
    const auto lexicalRevision = lexical_ ? lexical_->revision() : nullptr;
    const bool grammarChanged = grammar_.has_value() != static_cast<bool>(observedGrammar_) ||
                                (grammar_ && observedGrammar_ && *grammar_ != *observedGrammar_);
    if (grammarChanged || lexicalRevision != observedLexical_) {
        auto newGrammar = grammar_ ? std::make_shared<const parser::Grammar>(*grammar_) : nullptr;
        auto newIdentity = std::make_shared<const int>(0);
        observedGrammar_ = std::move(newGrammar);
        observedLexical_ = lexicalRevision;
        identity_ = std::move(newIdentity);
    }
    return identity_;
}

EngineFeature &EngineFeature::version(std::string value) {
    if (value.empty()) {
        throw std::runtime_error("EngineFeature::version: version cannot be empty");
    }

    touch();
    version_ = std::move(value);

    return *this;
}

EngineFeature &EngineFeature::description(std::string value) {
    touch();
    description_ = std::move(value);

    return *this;
}

EngineFeature &EngineFeature::provides(std::string capability) {
    if (capability.empty()) {
        throw std::runtime_error("EngineFeature::provides: capability cannot be empty");
    }

    touch();
    capabilities_.push_back(std::move(capability));

    return *this;
}

EngineFeature &EngineFeature::requiresCapability(std::string capability) {
    if (capability.empty()) {
        throw std::runtime_error("EngineFeature::requiresCapability: capability cannot be empty");
    }

    touch();
    requiredCapabilities_.push_back(std::move(capability));

    return *this;
}

EngineFeature &EngineFeature::dependsOn(std::string capability) {
    return requiresCapability(std::move(capability));
}

EngineFeature &EngineFeature::conflictsWith(std::string featureName) {
    if (featureName.empty()) {
        throw std::runtime_error("EngineFeature::conflictsWith: feature name cannot be empty");
    }

    touch();
    conflicts_.push_back(std::move(featureName));

    return *this;
}

EngineFeature &EngineFeature::onInstall(Installer installer) {
    if (!installer) {
        throw std::runtime_error("EngineFeature::onInstall: installer cannot be empty");
    }

    touch();
    installers_.push_back(std::move(installer));

    return *this;
}

const std::string &EngineFeature::name() const {
    return name_;
}

const std::string &EngineFeature::version() const {
    return version_;
}

const std::string &EngineFeature::description() const {
    return description_;
}

const std::vector<std::string> &EngineFeature::capabilities() const {
    return capabilities_;
}

const std::vector<std::string> &EngineFeature::requiredCapabilities() const {
    return requiredCapabilities_;
}

const std::vector<std::string> &EngineFeature::conflicts() const {
    return conflicts_;
}

void EngineFeature::install(EngineController &engine) const {
    // Structured features must never bypass dependency resolution or rollback.
    if (lexical_ || grammar_ || !dependencies_.empty()) {
        engine.installFeatures({*this});
        return;
    }
    InstallerScope scope{engine, name_};
    // A native callback may retain an alias to this feature. Freeze its list
    // before invoking any callback so edits cannot invalidate the iteration.
    const auto installers = installers_;
    for (const Installer &installer : installers)
        installer(engine);
}

EngineController::EngineController(EngineControllerOptions options)
    : preprocessMode_{options.preprocessMode},
      lexer_{options.duplicatePolicy, options.lexerDefaults, options.selectionPolicy},
      nodes_{options.duplicatePolicy}, parser_{options.duplicatePolicy}, runtime_{options.duplicatePolicy},
      sources_{options.duplicatePolicy}, preprocessor_{options.duplicatePolicy}, diagnostics_{},
      startDomain_{std::move(options.startDomain)}, features_{}, capabilities_{} {
}

registry::RegisterStatus EngineController::keyword(std::string keyword) {
    return lexer_.keyword(std::move(keyword));
}

registry::RegisterStatus EngineController::symbol(std::string symbol) {
    return lexer_.symbol(std::move(symbol));
}

registry::RegisterStatus EngineController::ensureKeyword(std::string keyword) {
    if (keyword.empty())
        throw std::runtime_error("EngineController::ensureKeyword: keyword cannot be empty");
    if (lexer_.isKeyword(keyword))
        return registry::RegisterStatus::Ignored;
    return lexer_.keyword(std::move(keyword));
}

registry::RegisterStatus EngineController::ensureSymbol(std::string symbol) {
    if (symbol.empty())
        throw std::runtime_error("EngineController::ensureSymbol: symbol cannot be empty");
    const auto &symbols = lexer_.symbols();
    if (std::find(symbols.begin(), symbols.end(), symbol) != symbols.end()) {
        return registry::RegisterStatus::Ignored;
    }
    return lexer_.symbol(std::move(symbol));
}

registry::RegisterStatus EngineController::directive(std::string name,
                                                     source::PreprocessorController::DirectiveHandler handler,
                                                     source::DirectiveMode mode) {
    return preprocessor_.directive(std::move(name), std::move(handler), mode);
}

registry::RegisterStatus EngineController::pragma(std::string name,
                                                  source::PreprocessorController::PragmaHandler handler) {
    return preprocessor_.pragma(std::move(name), std::move(handler));
}

registry::RegisterStatus EngineController::node(ast::NodeSchema schema) {
    return nodes_.registerNode(std::move(schema));
}

registry::RegisterStatus EngineController::parseRule(std::string domain, std::string key,
                                                     parser::ParseFn fn) {
    return parser_.rule(std::move(domain), std::move(key), std::move(fn));
}

registry::RegisterStatus EngineController::parseRule(const ids::ParseDomain &domain, std::string key,
                                                     parser::ParseFn fn) {
    return parser_.rule(domain, std::move(key), std::move(fn));
}

registry::RegisterStatus EngineController::fallback(std::string domain, parser::ParseFn fn) {
    return parser_.fallback(std::move(domain), std::move(fn));
}

registry::RegisterStatus EngineController::fallback(const ids::ParseDomain &domain, parser::ParseFn fn) {
    return parser_.fallback(domain, std::move(fn));
}

registry::RegisterStatus EngineController::prefix(std::string domain, std::string key, parser::PrefixFn fn) {
    return parser_.prefix(std::move(domain), std::move(key), std::move(fn));
}

registry::RegisterStatus EngineController::prefix(const ids::ParseDomain &domain, std::string key,
                                                  parser::PrefixFn fn) {
    return parser_.prefix(domain, std::move(key), std::move(fn));
}

registry::RegisterStatus EngineController::prefixFallback(std::string domain, std::string key,
                                                          parser::PrefixFn fn) {
    return parser_.prefixFallback(std::move(domain), std::move(key), std::move(fn));
}

registry::RegisterStatus EngineController::prefixFallback(const ids::ParseDomain &domain, std::string key,
                                                          parser::PrefixFn fn) {
    return parser_.prefixFallback(domain, std::move(key), std::move(fn));
}

registry::RegisterStatus EngineController::infix(std::string domain, std::string op, int precedence,
                                                 parser::InfixFn fn) {
    return parser_.infix(std::move(domain), std::move(op), precedence, std::move(fn));
}

registry::RegisterStatus EngineController::infix(std::string domain, std::string op, int precedence,
                                                 parser::Associativity associativity, parser::InfixFn fn) {
    return parser_.infix(std::move(domain), std::move(op), precedence, associativity, std::move(fn));
}

registry::RegisterStatus EngineController::infix(const ids::ParseDomain &domain, std::string op,
                                                 int precedence, parser::InfixFn fn) {
    return parser_.infix(domain, std::move(op), precedence, std::move(fn));
}

registry::RegisterStatus EngineController::infix(const ids::ParseDomain &domain, std::string op,
                                                 int precedence, parser::Associativity associativity,
                                                 parser::InfixFn fn) {
    return parser_.infix(domain, std::move(op), precedence, associativity, std::move(fn));
}

registry::RegisterStatus EngineController::postfix(std::string domain, std::string op, int precedence,
                                                   parser::PostfixFn fn) {
    return parser_.postfix(std::move(domain), std::move(op), precedence, std::move(fn));
}

registry::RegisterStatus EngineController::postfix(const ids::ParseDomain &domain, std::string op,
                                                   int precedence, parser::PostfixFn fn) {
    return parser_.postfix(domain, std::move(op), precedence, std::move(fn));
}

registry::RegisterStatus EngineController::expression(std::string kind, runtime::ExprHandler handler) {
    return runtime_.expression(std::move(kind), std::move(handler));
}

registry::RegisterStatus EngineController::expression(const ids::NodeKind &kind,
                                                      runtime::ExprHandler handler) {
    return runtime_.expression(kind, std::move(handler));
}

registry::RegisterStatus EngineController::statement(std::string kind, runtime::StmtHandler handler) {
    return runtime_.statement(std::move(kind), std::move(handler));
}

registry::RegisterStatus EngineController::statement(const ids::NodeKind &kind,
                                                     runtime::StmtHandler handler) {
    return runtime_.statement(kind, std::move(handler));
}

registry::RegisterStatus EngineController::declaration(std::string kind, runtime::DeclHandler handler) {
    return runtime_.declaration(std::move(kind), std::move(handler));
}

registry::RegisterStatus EngineController::declaration(const ids::NodeKind &kind,
                                                       runtime::DeclHandler handler) {
    return runtime_.declaration(kind, std::move(handler));
}

registry::RegisterStatus EngineController::binaryOperator(std::string op, runtime::BinaryHandler handler) {
    return runtime_.binaryOperator(std::move(op), std::move(handler));
}

registry::RegisterStatus EngineController::binaryOperator(const ids::Operation &op,
                                                          runtime::BinaryHandler handler) {
    return runtime_.binaryOperator(op, std::move(handler));
}

void EngineController::setBinaryNodeKind(std::string kind) {
    runtime_.setBinaryNodeKind(std::move(kind));
}

ast::NodePtr EngineController::makeNode(std::string kind) const {
    return ast::Node::make(std::move(kind));
}

ast::NodePtr EngineController::makeNode(const ids::NodeKind &kind) const {
    return ast::Node::make(kind);
}

std::vector<token::Token> EngineController::tokenize(const std::string &source) const {
    lexer::Lexer lexer{lexer_};

    try {
        return lexer.tokenize(source);
    } catch (const diagnostics::DiagnosticException &error) {
        diagnostics_.report(error.diagnostic());
        throw;
    } catch (const std::runtime_error &error) {
        diagnostics_.error(error.what());
        throw;
    }
}

source::PreprocessedSource EngineController::preprocess(const source::Source &sourceValue,
                                                        source::PreprocessOptions options) const {
    try {
        return preprocessor_.process(sourceValue, sources_, lexer_, diagnostics_, std::move(options));
    } catch (const diagnostics::DiagnosticException &error) {
        diagnostics_.report(error.diagnostic());
        throw;
    } catch (const std::runtime_error &error) {
        diagnostics_.error(error.what());
        throw;
    }
}

std::vector<token::Token> EngineController::tokenizeSource(const source::Source &sourceValue,
                                                           source::PreprocessOptions options) const {
    if (preprocessMode_ == PreprocessMode::Disabled) {
        try {
            return lexer::Lexer{lexer_}.tokenize(
                sourceValue.text, sourceValue.name.empty() ? sourceValue.id : sourceValue.name);
        } catch (const diagnostics::DiagnosticException &e) {
            diagnostics_.report(e.diagnostic());
            throw;
        } catch (const std::runtime_error &e) {
            diagnostics_.error(e.what());
            throw;
        }
    }
    const source::PreprocessedSource processed{preprocess(sourceValue, std::move(options))};
    lexer::Lexer lexer{lexer_};
    std::vector<token::Token> tokens{};

    try {
        for (const source::SourceFragment &fragment : processed.fragments) {
            std::vector<token::Token> fragmentTokens{lexer.tokenize(fragment.text, fragment.origin)};
            if (!fragmentTokens.empty()) {
                fragmentTokens.pop_back();
            }
            tokens.insert(tokens.end(), std::make_move_iterator(fragmentTokens.begin()),
                          std::make_move_iterator(fragmentTokens.end()));
        }
    } catch (const diagnostics::DiagnosticException &error) {
        diagnostics_.report(error.diagnostic());
        throw;
    } catch (const std::runtime_error &error) {
        diagnostics_.error(error.what());
        throw;
    }

    const diagnostics::SourceLocation &endLocation{processed.terminalLocation};
    tokens.push_back(
        {token::Kind::End, "", "", {endLocation, endLocation}, endLocation.line, endLocation.column});
    return tokens;
}

ast::NodePtr EngineController::parseSource(const source::Source &sourceValue,
                                           source::PreprocessOptions options) const {
    requireStartDomain("EngineController::parseSource");
    return parseTokens(tokenizeSource(sourceValue, std::move(options)), startDomain_);
}

ast::NodePtr EngineController::parseSource(const std::string &specifier,
                                           source::PreprocessOptions options) const {
    source::Source resolved{};
    try {
        resolved = sources_.resolve({specifier, {}});
    } catch (const std::runtime_error &error) {
        diagnostics_.error(error.what());
        throw;
    }
    return parseSource(resolved, std::move(options));
}

ast::NodePtr EngineController::parse(const std::string &source) const {
    requireStartDomain("EngineController::parse");

    return parse(source, startDomain_);
}

ast::NodePtr EngineController::parse(const std::string &source, std::string startDomain) const {
    return parseTokens(tokenize(source), std::move(startDomain));
}

ast::NodePtr EngineController::parseTokens(std::vector<token::Token> tokens) const {
    requireStartDomain("EngineController::parseTokens");

    return parseTokens(std::move(tokens), startDomain_);
}

ast::NodePtr EngineController::parseTokens(std::vector<token::Token> tokens, std::string startDomain) const {
    return parser::semanticAs<ast::NodePtr>(parseTokensValue(std::move(tokens), std::move(startDomain)));
}
parser::SemanticValue EngineController::parseTokensValue(std::vector<token::Token> tokens,
                                                         std::string startDomain) const {
    if (startDomain.empty()) {
        const std::string message{"EngineController::parseTokens: start domain cannot be empty"};
        diagnostics_.error(message);
        throw std::runtime_error(message);
    }

    parser::Parser parser{parser_, std::move(startDomain)};

    try {
        return parser.parseValue(std::move(tokens));
    } catch (const diagnostics::DiagnosticException &error) {
        diagnostics_.report(error.diagnostic());
        throw;
    } catch (const std::runtime_error &error) {
        diagnostics_.error(error.what());
        throw;
    }
}

void EngineController::validate(const ast::Node &node) const {
    try {
        nodes_.validate(node);
    } catch (const std::runtime_error &error) {
        diagnostics_.error(error.what(), node.span(), "ast.validation");
        throw;
    }
}

runtime::Value EngineController::eval(const ast::Node &node) const {
    runtime::Runtime runtime{runtime_};

    try {
        return runtime.eval(node);
    } catch (const std::runtime_error &error) {
        diagnostics_.error(error.what(), node.span(), "runtime.evaluation");
        throw;
    }
}

void EngineController::exec(const ast::Node &node) const {
    runtime::Runtime runtime{runtime_};

    try {
        runtime.exec(node);
    } catch (const std::runtime_error &error) {
        diagnostics_.error(error.what(), node.span(), "runtime.execution");
        throw;
    }
}

EngineFeature &EngineFeature::include(const EngineFeature &dependency) {
    dependencies_.push_back(std::make_shared<const EngineFeature>(dependency));
    touch();
    return *this;
}
EngineFeature EngineFeature::derived(std::string name) const {
    if (name.empty() || name == name_ ||
        std::find(conflicts_.begin(), conflicts_.end(), name) != conflicts_.end())
        throw std::runtime_error("Invalid derived feature name: " + name);
    auto child = *this;
    // A derived feature is a variant, not a second installation of its ancestor.
    child.conflicts_.push_back(name_);
    child.name_ = std::move(name);
    child.touch();
    return child;
}
lexer::LexerRegistry &EngineFeature::lexicalContributions() {
    if (!lexical_)
        lexical_.emplace(registry::DuplicatePolicy::Error, lexer::LexerDefaults::Empty,
                         lexer::SelectionPolicy::LongestMatch);
    return *lexical_;
}
parser::Grammar &EngineFeature::grammarContributions() {
    if (!grammar_)
        grammar_.emplace();
    return *grammar_;
}
bool EngineFeature::sameDefinition(const EngineFeature &other) const {
    return name_ == other.name_ && identity() == other.identity();
}

void EngineController::validateSyntax() const {
    lexer_.validate();
    if (const auto *grammar = parser_.installedGrammar()) {
        if (!parser_.hasEntry(startDomain_))
            throw std::runtime_error("Unknown or empty engine start domain: " + startDomain_);
        if (grammar->domains.contains(startDomain_) && grammar->start != startDomain_)
            throw std::runtime_error("Engine and declarative grammar have different start domains");
        for (const auto &terminal : grammar->terminals) {
            if (!lexer_.hasCategory(terminal))
                throw std::runtime_error("Unknown lexical category: " + terminal);
        }
    }
    for (const auto &warning : lexer_.validationWarnings())
        diagnostics_.warning(warning);
}
parser::SemanticValue EngineController::parseValue(const std::string &text) const {
    requireStartDomain("parseValue");
    return parseValue(text, startDomain_);
}
parser::SemanticValue EngineController::parseValue(const std::string &text, std::string domain) const {
    return parseTokensValue(tokenize(text), std::move(domain));
}
parser::SemanticValue EngineController::parseTokensValue(std::vector<token::Token> tokens) const {
    requireStartDomain("parseTokensValue");
    return parseTokensValue(std::move(tokens), startDomain_);
}
parser::SemanticValue EngineController::parseSourceValue(const source::Source &s,
                                                         source::PreprocessOptions o) const {
    requireStartDomain("parseSourceValue");
    return parseTokensValue(tokenizeSource(s, std::move(o)), startDomain_);
}
parser::SemanticValue EngineController::parseSourceValue(const std::string &specifier,
                                                         source::PreprocessOptions o) const {
    source::Source s;
    try {
        s = sources_.resolve({specifier, {}});
    } catch (const std::runtime_error &e) {
        diagnostics_.error(e.what());
        throw;
    }
    return parseSourceValue(s, std::move(o));
}
void EngineController::installFeatures(const std::vector<EngineFeature> &roots) {
    ensureSyntaxIdle();
    auto before = snapshot();
    try {
        // Install owned definitions, not references into the caller's vector.
        // Callbacks can edit that vector or its features without invalidating
        // the transaction's graph or changing the installed revision.
        const auto definitions = roots;
        std::unordered_map<std::string, const EngineFeature *> graph;
        std::vector<const EngineFeature *> order;
        std::unordered_set<std::string> collecting;
        std::function<void(const EngineFeature &)> collect = [&](const EngineFeature &f) {
            if (collecting.contains(f.name()))
                throw std::runtime_error("Feature dependency cycle: " + f.name());
            auto [it, inserted] = graph.emplace(f.name(), &f);
            if (!inserted) {
                if (!it->second->sameDefinition(f))
                    throw std::runtime_error("Conflicting feature identity: " + f.name());
                return;
            }
            order.push_back(&f);
            collecting.insert(f.name());
            for (auto &dep : f.dependencies())
                collect(*dep);
            collecting.erase(f.name());
        };
        for (const auto &f : definitions)
            collect(f);
        std::unordered_set<std::string> active, done;
        parser::Grammar grammar;
        bool hasGrammar = false;
        std::function<void(const EngineFeature &)> visit = [&](const EngineFeature &f) {
            if (done.contains(f.name()))
                return;
            const auto installed =
                std::find_if(features_.begin(), features_.end(),
                             [&](const InstalledFeature &entry) { return entry.name == f.name(); });
            if (installed != features_.end()) {
                if (!installed->definition || !installed->definition->sameDefinition(f))
                    throw std::runtime_error("Conflicting installed feature definition: " + f.name());
                done.insert(f.name());
                return;
            }
            if (!active.insert(f.name()).second)
                throw std::runtime_error("Feature cycle: " + f.name());
            for (auto &dep : f.dependencies())
                visit(*graph.at(dep->name()));
            for (auto &cap : f.requiredCapabilities())
                if (!before.hasCapability(cap)) {
                    const EngineFeature *provider = nullptr;
                    for (auto *candidate : order)
                        if (candidate != &f &&
                            std::find(candidate->capabilities().begin(), candidate->capabilities().end(),
                                      cap) != candidate->capabilities().end()) {
                            if (provider)
                                throw std::runtime_error("Ambiguous capability: " + cap);
                            provider = candidate;
                        }
                    if (!provider)
                        throw std::runtime_error("Missing capability: " + cap);
                    visit(*provider);
                }
            validateFeatureInstall(f);
            InstallerScope scope{*this, f.name()};
            if (f.lexical_)
                lexer_.install(*f.lexical_, false);
            if (f.grammar_) {
                grammar.merge(*f.grammar_);
                hasGrammar = true;
            }
            const auto installers = f.installers_;
            for (const auto &installer : installers)
                installer(*this);
            rememberFeature(f);
            active.erase(f.name());
            done.insert(f.name());
        };
        for (auto *f : order)
            visit(*f);
        if (hasGrammar) {
            if (grammar.start.empty() && !parser_.installedGrammar())
                grammar.start = startDomain_;
            if (startDomain_.empty() && !grammar.start.empty())
                startDomain_ = grammar.start;
            for (auto &terminal : grammar.terminals)
                if (!lexer_.hasCategory(terminal))
                    throw std::runtime_error("Unknown lexical category: " + terminal);
            grammar.install(parser_);
        }
        if (const auto *installedGrammar = parser_.installedGrammar();
            installedGrammar && startDomain_.empty())
            startDomain_ = installedGrammar->start;
        validateSyntax();
    } catch (const diagnostics::DiagnosticException &e) {
        restore(before);
        diagnostics_.report(e.diagnostic());
        throw;
    } catch (const std::exception &e) {
        restore(before);
        diagnostics_.error(e.what());
        throw;
    } catch (...) {
        restore(before);
        diagnostics_.error("Feature installation failed");
        throw;
    }
}

void EngineController::install(const EngineFeature &source) {
    ensureSyntaxIdle();
    const EngineFeature feature{source};
    if (feature.lexical_ || feature.grammar_ || !feature.dependencies_.empty()) {
        if (hasFeature(feature.name())) {
            const auto message = "Duplicate feature: " + feature.name();
            diagnostics_.error(message);
            throw std::runtime_error(message);
        }
        installFeatures({feature});
        return;
    }
    const EngineController before{snapshot()};
    try {
        validateFeatureInstall(feature);
        feature.install(*this);
        // A callback-only feature can still install a declarative grammar.
        // Apply the same cross-registry checks as structured installation.
        if (const auto *grammar = parser_.installedGrammar()) {
            if (startDomain_.empty())
                startDomain_ = grammar->start;
            validateSyntax();
        }
        rememberFeature(feature);
    } catch (const diagnostics::DiagnosticException &error) {
        restore(before);
        diagnostics_.report(error.diagnostic());
        throw;
    } catch (const std::exception &error) {
        restore(before);
        diagnostics_.error(error.what());
        throw;
    } catch (...) {
        restore(before);
        diagnostics_.error("Feature installation failed");
        throw;
    }
}

EngineController EngineController::snapshot() const {
    return *this;
}

void EngineController::ensureSyntaxIdle() const {
    if (lexer_.isScanning() || parser_.isParsing())
        throw std::runtime_error("Cannot replace or install engine configuration during syntax analysis");
}

EngineController &EngineController::operator=(const EngineController &other) {
    ensureSyntaxIdle();
    if (this == &other)
        return *this;
    preprocessMode_ = other.preprocessMode_;
    lexer_ = other.lexer_;
    nodes_ = other.nodes_;
    parser_ = other.parser_;
    runtime_ = other.runtime_;
    sources_ = other.sources_;
    preprocessor_ = other.preprocessor_;
    diagnostics_ = other.diagnostics_;
    startDomain_ = other.startDomain_;
    features_ = other.features_;
    capabilities_ = other.capabilities_;
    return *this;
}

void EngineController::restore(const EngineController &snapshot) {
    *this = snapshot;
}

bool EngineController::hasFeature(const std::string &name) const {
    return std::any_of(features_.begin(), features_.end(),
                       [&](const InstalledFeature &feature) { return feature.name == name; });
}

bool EngineController::hasCapability(const std::string &capability) const {
    return capabilities_.find(capability) != capabilities_.end();
}

void EngineController::registerCapability(std::string capability) {
    if (capability.empty()) {
        throw std::runtime_error("EngineController::registerCapability: capability cannot be empty");
    }

    capabilities_.insert(std::move(capability));
}

void EngineController::setStartDomain(std::string startDomain) {
    if (startDomain.empty()) {
        throw std::runtime_error("EngineController::setStartDomain: start domain cannot be empty");
    }

    ensureSyntaxIdle();
    const auto *installed = parser_.installedGrammar();
    if (installed && !parser_.hasEntry(startDomain))
        throw std::runtime_error("Unknown or empty engine start domain: " + startDomain);
    if (installed && installed->domains.contains(startDomain) && installed->start != startDomain) {
        auto updated = *installed;
        updated.start = startDomain;
        updated.replaceIn(parser_);
    }
    startDomain_ = std::move(startDomain);
}

const std::string &EngineController::startDomain() const {
    return startDomain_;
}

diagnostics::DiagnosticEngine &EngineController::diagnostics() {
    return diagnostics_;
}

const diagnostics::DiagnosticEngine &EngineController::diagnostics() const {
    return diagnostics_;
}

lexer::LexerRegistry &EngineController::lexer() {
    return lexer_;
}

const lexer::LexerRegistry &EngineController::lexer() const {
    return lexer_;
}

ast::NodeRegistry &EngineController::nodes() {
    return nodes_;
}

const ast::NodeRegistry &EngineController::nodes() const {
    return nodes_;
}

parser::ParserRegistry &EngineController::parser() {
    return parser_;
}

const parser::ParserRegistry &EngineController::parser() const {
    return parser_;
}

runtime::RuntimeRegistry &EngineController::runtime() {
    return runtime_;
}

const runtime::RuntimeRegistry &EngineController::runtime() const {
    return runtime_;
}

source::SourceController &EngineController::sources() {
    return sources_;
}

const source::SourceController &EngineController::sources() const {
    return sources_;
}

source::PreprocessorController &EngineController::preprocessor() {
    return preprocessor_;
}

const source::PreprocessorController &EngineController::preprocessor() const {
    return preprocessor_;
}

void EngineController::validateFeatureInstall(const EngineFeature &feature) const {
    if (hasFeature(feature.name())) {
        throw std::runtime_error("EngineController::validateFeatureInstall: duplicate feature '" +
                                 feature.name() + "'");
    }

    for (const std::string &conflict : feature.conflicts()) {
        if (hasFeature(conflict)) {
            throw std::runtime_error("EngineController::validateFeatureInstall: feature '" + feature.name() +
                                     "' conflicts with installed feature '" + conflict + "'");
        }
    }

    for (const InstalledFeature &installed : features_) {
        const auto iter{std::find(installed.conflicts.begin(), installed.conflicts.end(), feature.name())};

        if (iter != installed.conflicts.end()) {
            throw std::runtime_error("EngineController::validateFeatureInstall: installed feature '" +
                                     installed.name + "' conflicts with feature '" + feature.name() + "'");
        }
    }

    for (const std::string &requiredCapability : feature.requiredCapabilities()) {
        if (!hasCapability(requiredCapability)) {
            throw std::runtime_error("EngineController::validateFeatureInstall: feature '" + feature.name() +
                                     "' requires missing capability '" + requiredCapability + "'");
        }
    }
}

void EngineController::rememberFeature(const EngineFeature &feature) {
    features_.push_back({feature.name(), feature.version(), feature.capabilities(), feature.conflicts(),
                         std::make_shared<const EngineFeature>(feature)});

    for (const std::string &capability : feature.capabilities()) {
        registerCapability(capability);
    }
}

void EngineController::requireStartDomain(const std::string &owner) const {
    if (startDomain_.empty()) {
        const std::string message{owner + ": start domain is not configured"};
        diagnostics_.error(message);
        throw std::runtime_error(message);
    }
}

} // namespace novac::controllers
