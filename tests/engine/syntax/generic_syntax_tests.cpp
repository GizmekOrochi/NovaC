#include "../../tester.hpp"
#include "NovaC.hpp"
#include "novac/engine/syntax/Grammar.hpp"
#include <limits>
#include <algorithm>
#include <cstdint>
#include <set>

namespace {
using namespace novac;
using namespace novac::lexer;
using namespace novac::parser;
using ids::TokenKind;
LexerRegistry emptyLexer() {
    return LexerRegistry{registry::DuplicatePolicy::Error, LexerDefaults::Empty,
                         SelectionPolicy::LongestMatch};
}
template <class F> bool rejects(F f) {
    try {
        f();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}
LexerRegistry calculatorLexer() {
    auto l = emptyLexer();
    l.pattern("DIGIT", "[0-9]");
    l.regex("number", TokenKind{"N"}, "{DIGIT}+");
    l.literal("add", TokenKind{"ADD"}, "+");
    l.literal("mul", TokenKind{"MUL"}, "*");
    l.literal("lp", TokenKind{"LP"}, "(");
    l.literal("rp", TokenKind{"RP"}, ")");
    l.skipRegex("spaces", "[ \\t\\n\\r]+");
    return l;
}
Grammar calculatorGrammar() {
    Grammar g;
    g.start = "expr";
    g.domain<int>("expr");
    g.terminals = {"N", "ADD", "MUL", "LP", "RP"};
    using S = GrammarSymbol;
    using O = Production::Operator;
    g.productions.push_back({"number", "expr", {S::terminal("N", "n")}, [](auto &c) {
                                 return std::stoi(std::any_cast<token::Token>(c.at("n")).text);
                             }});
    g.productions.push_back(
        {"add",
         "expr",
         {S::nonterminal("expr", "a"), S::terminal("ADD"), S::nonterminal("expr", "b")},
         [](auto &c) { return std::any_cast<int>(c.at("a")) + std::any_cast<int>(c.at("b")); },
         O::Infix,
         10});
    g.productions.push_back(
        {"mul",
         "expr",
         {S::nonterminal("expr", "a"), S::terminal("MUL"), S::nonterminal("expr", "b")},
         [](auto &c) { return std::any_cast<int>(c.at("a")) * std::any_cast<int>(c.at("b")); },
         O::Infix,
         20});
    g.productions.push_back(
        {"group", "expr", {S::terminal("LP"), S::nonterminal("expr", "e"), S::terminal("RP")}, [](auto &c) {
             return c.at("e");
         }});
    return g;
}
} // namespace
TEST(GenericLexer, EmptyAndMaximalMunch) {
    auto l = emptyLexer();
    CHECK(Lexer{l}.tokenize("").size() == 1);
    for (auto s : {"42", "x", " ", "//", "\"a\""})
        CHECK(rejects([&] { Lexer{l}.tokenize(s); }));
    l.regex("a", TokenKind{"A"}, "a|ab", 99);
    l.literal("b", TokenKind{"B"}, "abc", -1);
    auto t = Lexer{l}.tokenize("ababc");
    CHECK(t.size() == 3);
    CHECK(t[0].rawText == "ab");
    CHECK(t[1].tag == "B");
}
TEST(GenericLexer, FragmentsPrioritiesAndPositions) {
    auto l = emptyLexer();
    l.pattern("LETTER", "[a-z]");
    l.regex("ident", TokenKind{"ID"}, "{LETTER}+");
    l.literal("if", TokenKind{"IF"}, "if");
    l.skipRegex("ws", "[ \\r\\n]+");
    auto t = Lexer{l}.tokenize("if\r\nifx", "source");
    CHECK(t[0].tag == "IF");
    CHECK(t[1].tag == "ID");
    CHECK(t[1].line == 2);
    CHECK(t[1].column == 1);
    CHECK(t[1].span.begin.offset == 4);
    CHECK(t[1].span.begin.file == "source");
}
TEST(GenericLexer, InvalidPatternsAndCandidates) {
    for (auto p : {"a*", "(", "[z-a]", "a{1025}", "(?=a)", "{MISSING}"}) {
        auto l = emptyLexer();
        l.regex("bad", TokenKind{"A"}, p);
        CHECK(rejects([&] { l.validate(); }));
    }
    auto l = emptyLexer();
    l.pattern("A", "{B}");
    l.pattern("B", "{A}");
    CHECK(rejects([&] { l.validate(); }));
    auto m = emptyLexer();
    m.recognize("bad", TokenKind{"BAD"},
                [](auto) -> std::optional<TokenRuleMatch> { return TokenRuleMatch{}; });
    CHECK(rejects([&] { Lexer{m}.tokenize("a"); }));
}
TEST(GenericLexer, ModesAndErrorCandidates) {
    auto l = emptyLexer();
    l.mode("S");
    l.skipLiteral("open", "[");
    l.setMode("open", "DEFAULT", ModeTransition::Push, "S");
    l.skipLiteral("nested", "[");
    l.setMode("nested", "S", ModeTransition::Push, "S");
    l.skipLiteral("close", "]");
    l.setMode("close", "S", ModeTransition::Pop);
    l.regex("content", TokenKind{"TEXT"}, "[a-z]+");
    l.setMode("content", "S");
    auto t = Lexer{l}.tokenize("[a[b]c]");
    CHECK(t.size() == 4);
    CHECK(t[1].text == "b");
    CHECK(rejects([&] { Lexer{l}.tokenize("[a"); }));
    CHECK(Lexer{l}.tokenize("[]").size() == 1);
    auto r = emptyLexer();
    r.tokenRule("error", 0, [](auto) -> std::optional<TokenRuleMatch> {
        TokenRuleMatch m{1};
        m.disposition = MatchDisposition::Error;
        m.code = "test.error";
        return m;
    });
    r.literal("long", TokenKind{"LONG"}, "ab");
    CHECK(Lexer{r}.tokenize("ab")[0].tag == "LONG");
    CHECK(rejects([&] { Lexer{r}.tokenize("a"); }));
}
TEST(GenericLexer, InheritedRuleAndAtomicMerge) {
    auto parent = emptyLexer();
    parent.literal("if", TokenKind{"IF"}, "if");
    auto child = parent;
    auto e = child.tokenRules().front();
    e.expression = "si";
    child.replaceRule("if", e);
    CHECK(Lexer{child}.tokenize("si")[0].tag == "IF");
    CHECK(Lexer{parent}.tokenize("if")[0].text == "if");
    auto invalid = emptyLexer();
    invalid.regex("bad", TokenKind{"BAD"}, "a*");
    CHECK(rejects([&] { child.install(invalid); }));
    CHECK(child.tokenRules().size() == 1);
}
TEST(GenericParser, DeclarativeCalculator) {
    auto l = calculatorLexer();
    ParserRegistry p;
    calculatorGrammar().install(p);
    CHECK((Parser{p, "expr"}.parseAs<int>(Lexer{l}.tokenize("2 + 10 * 4")) == 42));
    CHECK((Parser{p, "expr"}.parseAs<int>(Lexer{l}.tokenize("(2+10)*4")) == 48));
    CHECK(rejects([&] { Parser{p, "expr"}.parse(Lexer{l}.tokenize("2")); }));
}
TEST(GenericParser, HeterogeneousValuesAndFallbackRollback) {
    auto l = calculatorLexer();
    ParserRegistry p;
    p.declareDomain<int>("n");
    p.valueRule("n", TokenKind{"N"}, [](auto &c) -> ParseResult { return std::stoi(c.advance().text); });
    p.declareDomain<std::vector<int>>("list");
    p.valueFallback("list", [](auto &c) -> ParseResult {
        c.advance();
        return {};
    });
    p.valueFallback("list", [](auto &c) -> ParseResult {
        std::vector<int> result;
        while (!c.end())
            result.push_back(c.template parseAs<int>("n"));
        return result;
    });
    auto v = Parser{p, "list"}.parseAs<std::vector<int>>(Lexer{l}.tokenize("0 2 3"));
    CHECK(v.size() == 3);
    CHECK(v[0] == 0);
    p.declareDomain<bool>("boolean");
    p.valueRule("boolean", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return false;
    });
    CHECK((!Parser{p, "boolean"}.parseAs<bool>(Lexer{l}.tokenize("1"))));
}
TEST(GenericParser, InvalidTypesRecursionAndEof) {
    auto l = calculatorLexer();
    ParserRegistry p;
    p.declareDomain<int>("d");
    p.valueRule("d", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return std::string{};
    });
    CHECK(rejects([&] { Parser{p, "d"}.parseValue(Lexer{l}.tokenize("2")); }));
    p.declareDomain<int>("r");
    p.valueFallback("r", [](auto &c) -> ParseResult { return c.parseValue("r"); });
    CHECK(rejects([&] { Parser{p, "r"}.parseValue(Lexer{l}.tokenize("2")); }));
    auto t = Lexer{l}.tokenize("2");
    t.push_back(t.back());
    CHECK(rejects([&] { Parser{p, "d"}.parseValue(t); }));
}
TEST(GenericGrammar, EpsilonAmbiguityAndCycles) {
    using S = GrammarSymbol;
    Grammar g;
    g.start = "d";
    g.domain<int>("d");
    g.productions.push_back({"empty", "d", {}, [](auto &) { return 0; }});
    ParserRegistry p;
    g.install(p);
    CHECK((Parser{p, "d"}.parseAs<int>({}) == 0));
    g.productions.push_back({"other", "d", {}, [](auto &) { return 1; }});
    CHECK(rejects([&] {
        ParserRegistry q;
        g.install(q);
    }));
    g.productions = {{"loop", "d", {S::nonterminal("d")}, [](auto &) { return 0; }}};
    CHECK(rejects([&] {
        ParserRegistry q;
        g.install(q);
    }));
}
TEST(GenericEngine, FeatureDiamondRollbackAndPreprocess) {
    using namespace novac::controllers;
    EngineControllerOptions o;
    o.startDomain = "expr";
    o.lexerDefaults = LexerDefaults::Empty;
    o.selectionPolicy = SelectionPolicy::LongestMatch;
    o.preprocessMode = PreprocessMode::Disabled;
    EngineController e{o};
    EngineFeature common{"common"};
    common.lexicalContributions() = calculatorLexer();
    common.onInstall([](auto &engine) { calculatorGrammar().install(engine.parser()); });
    EngineFeature a{"a"}, b{"b"};
    a.include(common);
    b.include(common);
    e.installFeatures({a, b});
    CHECK(e.parseAs<int>("2+10*4") == 42);
    CHECK(e.hasFeature("common"));
    EngineFeature bad{"bad"};
    bad.lexicalContributions().regex("bad", TokenKind{"BAD"}, "x*");
    CHECK(rejects([&] { e.installFeatures({bad}); }));
    CHECK(!e.hasFeature("bad"));
    CHECK(e.parseAs<int>("42") == 42);
    CHECK(e.diagnostics().hasErrors());
}
TEST(GenericParser, DeferredClosure) {
    using State = std::unordered_map<std::string, int>;
    using Fn = std::function<void(State &)>;
    auto l = emptyLexer();
    l.literal("loop", TokenKind{"LOOP"}, "loop");
    l.regex("number", TokenKind{"N"}, "[0-9]+");
    l.skipLiteral("space", " ");
    Fn program;
    {
        ParserRegistry p;
        p.declareDomain<Fn>("program");
        p.valueRule("program", TokenKind{"LOOP"}, [](auto &c) -> ParseResult {
            c.advance();
            int limit = std::stoi(c.consumeKind(TokenKind{"N"}).text);
            return Fn{[limit](State &state) {
                while (state["x"] < limit)
                    ++state["x"];
            }};
        });
        program = Parser{p, "program"}.parseAs<Fn>(Lexer{l}.tokenize("loop 3"));
        CHECK(rejects([&] { Parser{p, "program"}.parseAs<Fn>(Lexer{l}.tokenize("loop 3 4")); }));
    }
    State a, b;
    program(a);
    program(b);
    CHECK(a["x"] == 3);
    CHECK(b["x"] == 3);
}
TEST(GenericEngine, StructuredFeaturesAcrossDependencies) {
    using namespace novac::controllers;
    EngineControllerOptions o;
    o.startDomain = "expr";
    o.lexerDefaults = LexerDefaults::Empty;
    o.selectionPolicy = SelectionPolicy::LongestMatch;
    o.preprocessMode = PreprocessMode::Disabled;
    auto grammar = calculatorGrammar();
    EngineFeature numbers{"numbers"};
    numbers.lexicalContributions().regex("number", TokenKind{"N"}, "{DIGIT}+");
    numbers.grammarContributions().domain<int>("expr");
    numbers.grammarContributions().terminals.insert("N");
    numbers.grammarContributions().productions.push_back(grammar.productions[0]);
    EngineFeature add{"add"};
    add.include(numbers);
    add.lexicalContributions().literal("plus", TokenKind{"ADD"}, "+");
    add.grammarContributions().terminals.insert("ADD");
    add.grammarContributions().productions.push_back(grammar.productions[1]);
    EngineFeature mul{"mul"};
    mul.include(numbers);
    mul.lexicalContributions().literal("times", TokenKind{"MUL"}, "*");
    mul.grammarContributions().terminals.insert("MUL");
    mul.grammarContributions().productions.push_back(grammar.productions[2]);
    EngineFeature fragments{"fragments"};
    fragments.lexicalContributions().pattern("DIGIT", "[0-9]");
    fragments.lexicalContributions().skipRegex("spaces", "[ ]+");
    EngineController a{o}, b{o};
    a.installFeatures({add, mul, fragments});
    b.installFeatures({mul, add, fragments});
    CHECK(a.parseAs<int>("2 + 10 * 4") == 42);
    CHECK(b.parseAs<int>("2 + 10 * 4") == 42);
    auto variant = add.derived("sum");
    auto rule = variant.lexicalContributions().tokenRules()[0];
    rule.expression = "plus";
    variant.lexicalContributions().replaceRule("plus", rule);
    EngineController c{o};
    c.installFeatures({variant, mul, fragments});
    CHECK(c.parseAs<int>("2 plus 10 * 4") == 42);
    CHECK(rejects([&] { a.parseAs<int>("2 plus 10 * 4"); }));
}
TEST(GenericParser, NonAssociativeAndMutation) {
    auto l = emptyLexer();
    l.regex("num", TokenKind{"N"}, "[0-9]+");
    l.literal("less", TokenKind{"LT"}, "<");
    ParserRegistry p;
    p.declareDomain<int>("d");
    p.valuePrefix("d", TokenKind{"N"}, [](auto &c) -> ParseResult { return std::stoi(c.advance().text); });
    p.valueInfix("d", TokenKind{"LT"}, 5, Associativity::None,
                 [](auto &, auto a, const auto &, auto b) -> SemanticValue {
                     return int(std::any_cast<int>(a) < std::any_cast<int>(b));
                 });
    CHECK(rejects([&] { Parser{p, "d"}.parseValue(Lexer{l}.tokenize("1<2<3")); }));
    p.declareDomain<int>("m");
    p.valueRule("m", TokenKind{"N"}, [&](auto &c) -> ParseResult {
        p.declareDomain<int>("bad");
        c.advance();
        return 1;
    });
    CHECK(rejects([&] { Parser{p, "m"}.parseValue(Lexer{l}.tokenize("1")); }));
}
TEST(GenericEngine, CapabilityResolutionAndCycles) {
    using namespace novac::controllers;
    EngineController engine;
    EngineFeature a{"a"}, b{"b"}, c{"c"};
    a.provides("cap");
    b.provides("cap");
    c.requiresCapability("cap");
    CHECK(rejects([&] { engine.installFeatures({a, b, c}); }));
    CHECK(!engine.hasFeature("a"));
    EngineFeature x{"x"}, y{"y"};
    x.provides("x").requiresCapability("y");
    y.provides("y").requiresCapability("x");
    CHECK(rejects([&] { engine.installFeatures({x, y}); }));
    CHECK(!engine.hasFeature("x"));
    engine.installFeatures({c, a});
    CHECK(engine.hasFeature("c"));
}
TEST(GenericLexer, LegacyOrderOnlyCallsWinnerAndRawText) {
    LexerRegistry l;
    int a = 0, b = 0;
    l.tokenRule("first", 10, [&](auto s) -> std::optional<TokenRuleMatch> {
        ++a;
        if (s.starts_with("%%"))
            return TokenRuleMatch{2, token::Kind::Symbol, "transformed"};
        return {};
    });
    l.tokenRule("second", 0, [&](auto) -> std::optional<TokenRuleMatch> {
        ++b;
        return {};
    });
    auto t = Lexer{l}.tokenize("%%");
    CHECK(a == 1);
    CHECK(b == 0);
    CHECK(t[0].rawText == "%%");
    CHECK(t[0].text == "transformed");
}
TEST(GenericLexer, CallbackBoundsAndStress) {
    for (std::size_t n : {0u, 2u}) {
        auto l = emptyLexer();
        l.tokenRule("invalid", 0, [n](auto) -> std::optional<TokenRuleMatch> { return TokenRuleMatch{n}; });
        CHECK(rejects([&] { Lexer{l}.tokenize("a"); }));
    }
    auto l = emptyLexer();
    l.regex("long", TokenKind{"A"}, "(a|aa)+");
    auto t = Lexer{l}.tokenize(std::string(20000, 'a'));
    CHECK(t.size() == 2);
    CHECK(t[0].rawText.size() == 20000);
}
TEST(GenericParser, AssociativeAndPostfix) {
    auto l = emptyLexer();
    l.regex("num", TokenKind{"N"}, "[0-9]+");
    l.literal("minus", TokenKind{"SUB"}, "-");
    l.literal("power", TokenKind{"POW"}, "^");
    l.literal("bang", TokenKind{"DOUBLE"}, "!");
    ParserRegistry p;
    p.declareDomain<int>("d");
    p.valuePrefix("d", TokenKind{"N"}, [](auto &c) -> ParseResult { return std::stoi(c.advance().text); });
    p.valueInfix("d", TokenKind{"SUB"}, 5, Associativity::Left,
                 [](auto &, auto a, const auto &, auto b) -> SemanticValue {
                     return std::any_cast<int>(a) - std::any_cast<int>(b);
                 });
    p.valueInfix("d", TokenKind{"POW"}, 10, Associativity::Right,
                 [](auto &, auto a, const auto &, auto b) -> SemanticValue {
                     int r = 1;
                     for (int i = 0; i < std::any_cast<int>(b); ++i)
                         r *= std::any_cast<int>(a);
                     return r;
                 });
    p.valuePostfix("d", TokenKind{"DOUBLE"}, 20,
                   [](auto &, auto a, const auto &) -> SemanticValue { return 2 * std::any_cast<int>(a); });
    Parser parser{p, "d"};
    CHECK(parser.parseAs<int>(Lexer{l}.tokenize("10-3-2")) == 5);
    CHECK(parser.parseAs<int>(Lexer{l}.tokenize("2^3^2")) == 512);
    CHECK(parser.parseAs<int>(Lexer{l}.tokenize("2^3!")) == 64);
}
TEST(GenericGrammar, FirstFollowAcrossDomains) {
    using S = GrammarSymbol;
    auto l = calculatorLexer();
    Grammar g;
    g.start = "start";
    g.domain<int>("start");
    g.domain<int>("optional");
    g.terminals = {"N", "RP"};
    g.productions = {{"start",
                      "start",
                      {S::nonterminal("optional", "n", typeid(int)), S::terminal("RP")},
                      [](auto &c) { return c.at("n"); }},
                     {"some",
                      "optional",
                      {S::terminal("N", "n")},
                      [](auto &c) { return std::stoi(std::any_cast<token::Token>(c.at("n")).text); }},
                     {"none", "optional", {}, [](auto &) { return 0; }}};
    ParserRegistry p;
    g.install(p);
    Parser parser{p, "start"};
    CHECK(parser.parseAs<int>(Lexer{l}.tokenize("9)")) == 9);
    CHECK(parser.parseAs<int>(Lexer{l}.tokenize(")")) == 0);
}
TEST(GenericEngine, DisabledPreprocessingKeepsHash) {
    using namespace novac::controllers;
    EngineControllerOptions o;
    o.lexerDefaults = LexerDefaults::Empty;
    o.selectionPolicy = SelectionPolicy::LongestMatch;
    o.preprocessMode = PreprocessMode::Disabled;
    EngineController e{o};
    e.lexer().literal("hash", TokenKind{"HASH"}, "#");
    auto tokens = e.tokenizeSource(source::Source{"id", "source.nc", "#"});
    CHECK(tokens[0].tag == "HASH");
    CHECK(tokens[0].span.begin.file == "source.nc");
    CHECK(tokens[0].span.end.offset == 1);
}

namespace {
using namespace novac::controllers;
EngineControllerOptions genericOptions(std::string domain = "expr") {
    return {registry::DuplicatePolicy::Error, std::move(domain), LexerDefaults::Empty,
            SelectionPolicy::LongestMatch, PreprocessMode::Disabled};
}
std::string diagnosticCode(const std::function<void()> &operation) {
    try {
        operation();
    } catch (const diagnostics::DiagnosticException &error) {
        return error.diagnostic().code;
    }
    return {};
}
EngineFeature basicNumbers() {
    EngineFeature feature{"numbers"};
    feature.lexicalContributions().regex("integer", TokenKind{"N"}, "[0-9]+");
    auto &grammar = feature.grammarContributions();
    grammar.domain<int>("expr");
    grammar.terminals.insert("N");
    grammar.productions.push_back(calculatorGrammar().productions.front());
    return feature;
}
EngineFeature binaryFeature(const EngineFeature &numbers, std::string name, std::string terminal,
                            std::string spelling, std::size_t productionIndex) {
    EngineFeature feature{std::move(name)};
    feature.include(numbers);
    feature.lexicalContributions().literal(terminal, TokenKind{terminal}, std::move(spelling));
    auto &grammar = feature.grammarContributions();
    grammar.terminals.insert(terminal);
    grammar.productions.push_back(calculatorGrammar().productions.at(productionIndex));
    return feature;
}
} // namespace

TEST(GenericStabilization, SuccessiveFeatureInstallationAndRecompilation) {
    int installations = 0;
    auto numbers = basicNumbers();
    numbers.onInstall([&](auto &) { ++installations; });
    auto addition = binaryFeature(numbers, "addition", "ADD", "+", 1);
    auto multiplication = binaryFeature(numbers, "multiplication", "MUL", "*", 2);
    EngineFeature postfix{"postfix"};
    postfix.lexicalContributions().literal("double", TokenKind{"DOUBLE"}, "!");
    auto &postfixGrammar = postfix.grammarContributions();
    postfixGrammar.terminals.insert("DOUBLE");
    postfixGrammar.productions.push_back(
        {"double",
         "expr",
         {GrammarSymbol::nonterminal("expr", "a"), GrammarSymbol::terminal("DOUBLE")},
         [](const Captures &c) { return 2 * std::any_cast<int>(c.at("a")); },
         Production::Operator::Postfix,
         30});
    EngineFeature wrapper{"wrapper"};
    wrapper.lexicalContributions().literal("close", TokenKind{"RP"}, ")");
    auto &wrapperGrammar = wrapper.grammarContributions();
    wrapperGrammar.domain<int>("wrapper");
    wrapperGrammar.terminals.insert("RP");
    wrapperGrammar.productions.push_back(
        {"wrapper",
         "wrapper",
         {GrammarSymbol::nonterminal("expr", "value"), GrammarSymbol::terminal("RP")},
         [](const Captures &c) { return c.at("value"); }});

    EngineController a{genericOptions()};
    a.installFeatures({numbers});
    CHECK(a.parseAs<int>("2") == 2);
    a.installFeatures({addition});
    CHECK(a.parseAs<int>("2+10") == 12);
    a.installFeatures({multiplication});
    CHECK(a.parseAs<int>("2+10*4") == 42);
    a.installFeatures({postfix});
    a.installFeatures({wrapper});
    CHECK(a.parseAs<int>("2+10*4!)", "wrapper") == 82);
    a.installFeatures({numbers, addition, multiplication, wrapper});
    CHECK(installations == 1);
    CHECK(rejects([&] { a.install(numbers); }));

    EngineController b{genericOptions()};
    b.installFeatures({addition});
    b.installFeatures({multiplication});
    CHECK(b.parseAs<int>("2+10*4") == 42);
    CHECK(installations == 2);
    EngineController c{genericOptions()};
    c.installFeatures({numbers, addition, multiplication, postfix, wrapper});
    CHECK(c.parseAs<int>("2+10*4!)", "wrapper") == 82);
    CHECK(installations == 3);
}

TEST(GenericStabilization, FeatureBorrowedContributionRevision) {
    auto original = basicNumbers();
    auto &grammar = original.grammarContributions();
    auto &lexical = original.lexicalContributions();
    auto unchanged = original;
    CHECK(original.sameDefinition(unchanged));
    CHECK(original.identity() == unchanged.identity());
    auto firstCopy = original;
    grammar.productions.front().action = [](const Captures &) { return 7; };
    CHECK(!original.sameDefinition(firstCopy));
    CHECK(original.identity() != firstCopy.identity());
    EngineController engine{genericOptions()};
    engine.installFeatures({firstCopy});
    CHECK(rejects([&] { engine.installFeatures({original}); }));
    CHECK(engine.parseAs<int>("42") == 42);
    auto secondCopy = original;
    lexical.literal("extra", TokenKind{"OTHER"}, "x");
    CHECK(!original.sameDefinition(secondCopy));
    EngineController another{genericOptions()};
    CHECK(rejects([&] { another.installFeatures({original, secondCopy}); }));
    CHECK(!another.hasFeature("numbers"));
    another.installFeatures({original});
    CHECK(another.parseAs<int>("42") == 7);
}

TEST(GenericStabilization, GrammarFollowRecomputedAcrossInstalls) {
    using S = GrammarSymbol;
    ParserRegistry parser;
    Grammar first;
    first.start = "optional";
    first.domain<int>("optional");
    first.terminals.insert("N");
    first.productions = {
        {"number",
         "optional",
         {S::terminal("N", "n")},
         [](const Captures &c) { return std::stoi(std::any_cast<token::Token>(c.at("n")).text); }},
        {"empty", "optional", {}, [](const Captures &) { return 0; }}};
    first.install(parser);
    CHECK((Parser{parser, "optional"}.parseAs<int>({}) == 0));
    Grammar second;
    second.domain<int>("wrapper");
    second.domain<Unit>("flag");
    second.terminals.insert("RP");
    second.terminals.insert("ADD");
    second.productions = {{"wrap",
                           "wrapper",
                           {S::nonterminal("optional", "value"), S::nonterminal("flag"), S::terminal("RP")},
                           [](const Captures &c) { return c.at("value"); }},
                          {"flag", "flag", {S::terminal("ADD")}, [](const Captures &) { return Unit{}; }},
                          {"empty-flag", "flag", {}, [](const Captures &) { return Unit{}; }}};
    second.install(parser);
    auto lexer = calculatorLexer();
    CHECK((Parser{parser, "wrapper"}.parseAs<int>(Lexer{lexer}.tokenize(")")) == 0));
    CHECK((Parser{parser, "wrapper"}.parseAs<int>(Lexer{lexer}.tokenize("9+)")) == 9));
    CHECK((Parser{parser, "wrapper"}.parseAs<int>(Lexer{lexer}.tokenize("+)")) == 0));
    CHECK((Parser{parser, "optional"}.parseAs<int>({}) == 0));
}

TEST(GenericStabilization, GrammarActionTypesAndProvenance) {
    auto grammar = calculatorGrammar();
    grammar.productions.front().action = [](const Captures &) { return false; };
    ParserRegistry parser;
    CHECK(rejects([&] { grammar.install(parser); }));
    grammar.productions.front().action = [](const Captures &) -> SemanticValue { return false; };
    grammar.productions.front().provenance =
        diagnostics::SourceSpan{{"grammar.nc", 10, 2, 1}, {"grammar.nc", 20, 2, 11}};
    grammar.install(parser);
    auto lexer = calculatorLexer();
    bool diagnosed = false;
    try {
        Parser{parser, "expr"}.parseValue(Lexer{lexer}.tokenize("1", "input.nc"));
    } catch (const diagnostics::DiagnosticException &error) {
        diagnosed = true;
        CHECK(error.diagnostic().code == "parser.result-type");
        CHECK(error.diagnostic().message.find("number") != std::string::npos);
        CHECK(error.diagnostic().span.begin.file == "input.nc");
        CHECK(error.diagnostic().labels.size() == 1);
        CHECK(error.diagnostic().labels.front().span.begin.file == "grammar.nc");
    }
    CHECK(diagnosed);
}

TEST(GenericStabilization, GrammarRejectsUnproductiveAndConflictingProductions) {
    using S = GrammarSymbol;
    Grammar grammar;
    grammar.start = "d";
    grammar.domain<int>("d");
    grammar.terminals = {"N"};
    grammar.productions = {
        {"no-base", "d", {S::terminal("N"), S::nonterminal("d")}, [](const Captures &) { return 0; }}};
    ParserRegistry parser;
    CHECK(rejects([&] { grammar.install(parser); }));
    grammar.productions = {
        {"one", "d", {S::terminal("N")}, [](const Captures &) { return 1; }},
        {"two", "d", {S::terminal("N"), S::terminal("N")}, [](const Captures &) { return 2; }}};
    ParserRegistry replace{registry::DuplicatePolicy::Replace};
    CHECK(rejects([&] { grammar.install(replace); }));
    grammar.productions.pop_back();
    grammar.install(replace);
    CHECK(rejects([&] {
        replace.valueRule("d", TokenKind{"N"}, [](auto &c) -> ParseResult {
            c.advance();
            return 9;
        });
    }));
    grammar.productions.front().action = [](const Captures &) { return 7; };
    grammar.replaceIn(replace);
    auto lexer = calculatorLexer();
    CHECK((Parser{replace, "d"}.parseAs<int>(Lexer{lexer}.tokenize("1")) == 7));
}

TEST(GenericStabilization, FailedGrammarExtensionPreservesManualAndGeneratedRules) {
    auto numbers = basicNumbers();
    auto addition = binaryFeature(numbers, "addition", "ADD", "+", 1);
    EngineController engine{genericOptions()};
    engine.parser().declareDomain<int>("manual");
    engine.parser().valueRule("manual", TokenKind{"N"}, [](auto &context) -> ParseResult {
        context.advance();
        return 99;
    });
    engine.installFeatures({addition});
    EngineFeature bad{"bad"};
    bad.provides("bad-cap");
    bad.lexicalContributions().literal("bad", TokenKind{"BAD"}, "?");
    auto &grammar = bad.grammarContributions();
    grammar.terminals.insert("BAD");
    grammar.productions.push_back(
        {"duplicate", "expr", {GrammarSymbol::terminal("N")}, [](const Captures &) { return 0; }});
    CHECK(rejects([&] { engine.installFeatures({bad}); }));
    CHECK(!engine.hasFeature("bad"));
    CHECK(!engine.hasCapability("bad-cap"));
    CHECK(engine.parseAs<int>("2+3") == 5);
    CHECK(engine.parseAs<int>("1", "manual") == 99);
    CHECK(rejects([&] { engine.tokenize("?"); }));
    CHECK(engine.diagnostics().hasErrors());
}

TEST(GenericStabilization, LexicalSwitchAndNestedTransitions) {
    auto lexer = emptyLexer();
    lexer.mode("A");
    lexer.mode("B");
    lexer.skipLiteral("enter", "[");
    lexer.setMode("enter", "DEFAULT", ModeTransition::Push, "A");
    lexer.skipLiteral("switch", ":");
    lexer.setMode("switch", "A", ModeTransition::Switch, "B");
    lexer.regex("text", TokenKind{"TEXT"}, "[a-z]+");
    lexer.setMode("text", "B");
    lexer.skipLiteral("leave", "]");
    lexer.setMode("leave", "B", ModeTransition::Pop);
    CHECK(Lexer{lexer}.tokenize("[:hello][:world]")[1].text == "world");
    CHECK(diagnosticCode([&] { Lexer{lexer}.tokenize("[:hello"); }) == "lexer.unclosed-mode");
    CHECK(Lexer{lexer}.tokenize("[:x]").size() == 2);
    lexer.skipLiteral("underflow", "]");
    lexer.setMode("underflow", "DEFAULT", ModeTransition::Pop);
    CHECK(diagnosticCode([&] { Lexer{lexer}.tokenize("]"); }) == "lexer.mode-underflow");
    lexer.setMode("enter", "DEFAULT", ModeTransition::Push, "UNKNOWN");
    CHECK(rejects([&] { lexer.validate(); }));
}

TEST(GenericStabilization, RegexByteAlphabetAndRepetitionBoundaries) {
    auto lexer = emptyLexer();
    lexer.regex("nul", TokenKind{"NUL"}, "\\x00+");
    lexer.regex("bytes", TokenKind{"HIGH"}, "[\\x80-\\xff]{2,3}");
    lexer.regex("bounded", TokenKind{"B"}, "(ab|a){2,4}");
    lexer.regex("unbounded", TokenKind{"U"}, "c{2,}");
    lexer.skipLiteral("space", " ");
    std::string input{"\0\0", 2};
    input += " \xc3\xa9 aabab ccccc";
    auto tokens = Lexer{lexer}.tokenize(input);
    CHECK(tokens[0].rawText == std::string(2, '\0'));
    CHECK(tokens[1].rawText == "\xc3\xa9");
    CHECK(tokens[1].span.end.offset - tokens[1].span.begin.offset == 2);
    CHECK(tokens[2].rawText == "aabab");
    CHECK(tokens[3].rawText == "ccccc");
    CHECK(tokens[0].tag == "NUL");
}

TEST(GenericStabilization, RegexMalformedAndNullableSubexpressions) {
    for (const auto *expression : {"[", "[]", "a{2,1}", "a**", "a{,2}", "a$", "^a", "\\1", "a|", "(a?)*"}) {
        auto lexer = emptyLexer();
        lexer.regex("bad", TokenKind{"BAD"}, expression);
        CHECK(rejects([&] { lexer.validate(); }));
    }
    auto lexer = emptyLexer();
    lexer.pattern("Namespace::MAYBE", "(a?)");
    lexer.regex("valid", TokenKind{"VALID"}, "{Namespace::MAYBE}*b");
    CHECK(Lexer{lexer}.tokenize("aaaaab").front().rawText == "aaaaab");
    CHECK(Lexer{lexer}.tokenize("b").front().rawText == "b");
}

TEST(GenericStabilization, CallbackAssignmentAndReservedEof) {
    auto lexer = emptyLexer();
    lexer.recognize("attempt", TokenKind{"A"}, [&](auto) -> std::optional<TokenRuleMatch> {
        lexer = emptyLexer();
        return TokenRuleMatch{1};
    });
    CHECK(diagnosticCode([&] { Lexer{lexer}.tokenize("a"); }) == "lexer.callback-error");
    CHECK(lexer.tokenRules().size() == 1);
    auto copied = lexer;
    copied.removeRule("attempt");
    copied.tokenRule(
        "eof", 0, [](auto) -> std::optional<TokenRuleMatch> { return TokenRuleMatch{1, token::Kind::End}; });
    CHECK(diagnosticCode([&] { Lexer{copied}.tokenize("a"); }) == "lexer.invalid-rule-result");
    copied.removeRule("eof");
    copied.recognize("empty-text", TokenKind{"A"}, [](auto) -> std::optional<TokenRuleMatch> {
        TokenRuleMatch match{1};
        match.preserveEmptyText = true;
        return match;
    });
    const auto tokens = Lexer{copied}.tokenize("a");
    CHECK(tokens[0].text.empty());
    CHECK(tokens[0].rawText == "a");
}

TEST(GenericStabilization, BytePositionsAndLegacyDecodedText) {
    LexerRegistry lexer;
    auto tokens = Lexer{lexer}.tokenize("\t/*x\r\ny*/ \"a\\n\"_str", "included.nc");
    CHECK(tokens.size() == 2);
    CHECK(tokens[0].text == "a\n");
    CHECK(tokens[0].rawText == "\"a\\n\"_str");
    CHECK(tokens[0].suffix == "_str");
    CHECK(tokens[0].line == 2);
    CHECK(tokens[0].column == 5);
    CHECK(tokens[0].span.begin.offset == 10);
    CHECK(tokens.back().span.begin == tokens[0].span.end);
    auto bytes = emptyLexer();
    bytes.regex("utf8", TokenKind{"UTF8"}, "[\\x80-\\xff]+");
    bytes.skipRegex("spaces", "[ \t\r\n]+");
    auto utf = Lexer{bytes}.tokenize("\xc3\xa9\r\n\t\xc3\xa9", "bytes.nc");
    CHECK(utf[0].column == 1);
    CHECK(utf[0].span.end.column == 3);
    CHECK(utf[1].line == 2);
    CHECK(utf[1].column == 2);
    CHECK(utf[1].span.begin.offset == 5);
    CHECK(utf.back().span.begin.offset == 7);
}

TEST(GenericStabilization, ModernCategoryDoesNotMatchLegacySpelling) {
    ParserRegistry parser;
    parser.rule("legacy", "plus", [](auto &c) -> ast::NodePtr {
        c.advance();
        return {};
    });
    auto lexer = emptyLexer();
    lexer.literal("modern", TokenKind{"MODERN"}, "plus");
    CHECK(diagnosticCode([&] { Parser{parser, "legacy"}.parseValue(Lexer{lexer}.tokenize("plus")); }) ==
          "parser.no-rule");
    parser.declareDomain<int>("modern");
    parser.valueRule("modern", TokenKind{"A"}, [](auto &c) -> ParseResult {
        c.advance();
        return 1;
    });
    parser.valueRule("modern", TokenKind{"B"}, [](auto &c) -> ParseResult {
        c.advance();
        return 2;
    });
    auto a = emptyLexer();
    auto b = emptyLexer();
    a.literal("same", TokenKind{"A"}, "plus");
    b.literal("same", TokenKind{"B"}, "plus");
    CHECK((Parser{parser, "modern"}.parseAs<int>(Lexer{a}.tokenize("plus")) == 1));
    CHECK((Parser{parser, "modern"}.parseAs<int>(Lexer{b}.tokenize("plus")) == 2));
}

TEST(GenericStabilization, SemanticValuesIncludingEmptyAndOwnedHandles) {
    struct Data {
        int number;
        std::string name;
    };
    auto lexer = calculatorLexer();
    auto tokens = Lexer{lexer}.tokenize("1");
    ParserRegistry parser;
    parser.declareDomain<Unit>("unit");
    parser.valueRule("unit", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return Unit{};
    });
    CHECK((Parser{parser, "unit"}.parseValue(tokens).type() == typeid(Unit)));
    parser.declareDomain<std::string>("string");
    parser.valueRule("string", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return std::string{};
    });
    CHECK((Parser{parser, "string"}.parseAs<std::string>(tokens).empty()));
    parser.declareDomain<Data>("data");
    parser.valueRule("data", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return Data{3, "value"};
    });
    CHECK((Parser{parser, "data"}.parseAs<Data>(tokens).number == 3));
    parser.declareDomain<std::shared_ptr<Data>>("handle");
    parser.valueRule("handle", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return std::make_shared<Data>(Data{5, "owned"});
    });
    auto handle = Parser{parser, "handle"}.parseAs<std::shared_ptr<Data>>(tokens);
    CHECK(handle->name == "owned");
    parser.declareDomain<Data *>("pointer");
    parser.valueRule("pointer", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return static_cast<Data *>(nullptr);
    });
    CHECK((Parser{parser, "pointer"}.parseAs<Data *>(tokens) == nullptr));
    parser.declareDomain<int>("bad");
    parser.valueRule("bad", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return SemanticValue{};
    });
    CHECK(diagnosticCode([&] { Parser{parser, "bad"}.parseValue(tokens); }) == "parser.result-type");
}

TEST(GenericStabilization, ParserRejectionAndAssignmentGuards) {
    auto lexer = calculatorLexer();
    auto tokens = Lexer{lexer}.tokenize("1");
    ParserRegistry parser;
    parser.declareDomain<int>("prefix");
    parser.valuePrefixFallback("prefix", TokenKind{"N"}, [](auto &c) -> ParseResult {
        c.advance();
        return {};
    });
    parser.valuePrefix("prefix", TokenKind{"N"},
                       [](auto &c) -> ParseResult { return std::stoi(c.advance().text); });
    CHECK((Parser{parser, "prefix"}.parseAs<int>(tokens) == 1));
    parser.declareDomain<int>("mutation");
    parser.valueRule("mutation", TokenKind{"N"}, [&](auto &c) -> ParseResult {
        parser = ParserRegistry{};
        c.advance();
        return 1;
    });
    CHECK(diagnosticCode([&] { Parser{parser, "mutation"}.parseValue(tokens); }) == "parser.callback-error");
    CHECK((Parser{parser, "prefix"}.parseAs<int>(tokens) == 1));
    parser.declareDomain<int>("recursion");
    parser.valueFallback("recursion", [](auto &c) -> ParseResult { return c.parseValue("recursion", 5); });
    CHECK(diagnosticCode([&] { Parser{parser, "recursion"}.parseValue(tokens); }) == "parser.recursion");
    parser.declareDomain<int>("no-progress");
    parser.valueFallback("no-progress", [](auto &) -> ParseResult { return 0; });
    CHECK(diagnosticCode([&] { Parser{parser, "no-progress"}.parseValue(tokens); }) == "parser.no-progress");
    parser.declareDomain<int>("fatal");
    bool secondCalled = false;
    parser.valueFallback("fatal", [](auto &c) -> ParseResult {
        c.advance();
        throw 1;
    });
    parser.valueFallback("fatal", [&](auto &) -> ParseResult {
        secondCalled = true;
        return 0;
    });
    CHECK(diagnosticCode([&] { Parser{parser, "fatal"}.parseValue(tokens); }) == "parser.callback-error");
    CHECK(!secondCalled);
}

TEST(GenericStabilization, ParserTokenStreamAndPartialParsing) {
    auto lexer = calculatorLexer();
    auto tokens = Lexer{lexer}.tokenize("1 2");
    ParserRegistry parser;
    parser.declareDomain<int>("number");
    parser.valueRule("number", TokenKind{"N"}, [](auto &c) -> ParseResult {
        CHECK(c.peek(std::numeric_limits<std::size_t>::max()).kind == token::Kind::End);
        return std::stoi(c.advance().text);
    });
    CHECK(std::any_cast<int>(Parser{parser, "number"}.parsePartialValue(tokens)) == 1);
    CHECK(diagnosticCode([&] { Parser{parser, "number"}.parseValue(tokens); }) == "parser.trailing-token");
    tokens.pop_back();
    tokens.pop_back();
    CHECK((Parser{parser, "number"}.parseAs<int>(tokens) == 1));
    tokens.front().tag = "$end";
    CHECK(diagnosticCode([&] { Parser{parser, "number"}.parseValue(tokens); }) == "parser.invalid-stream");
}

TEST(GenericStabilization, MultiLevelInheritanceAndFeatureCycle) {
    auto parent = basicNumbers();
    parent.provides("number-capability");
    auto child = parent.derived("child");
    auto &childLexer = child.lexicalContributions();
    auto rule = childLexer.tokenRules().front();
    rule.expression = "[1-9][0-9]*";
    childLexer.replaceRule("integer", rule);
    auto grandchild = child.derived("grandchild");
    auto &grandchildLexer = grandchild.lexicalContributions();
    rule = grandchildLexer.tokenRules().front();
    rule.expression = "[5-9][0-9]*";
    grandchildLexer.replaceRule("integer", rule);
    EngineController a{genericOptions()}, b{genericOptions()}, c{genericOptions()};
    a.installFeatures({parent});
    b.installFeatures({child});
    c.installFeatures({grandchild});
    CHECK(a.parseAs<int>("0") == 0);
    CHECK(b.parseAs<int>("1") == 1);
    CHECK(c.parseAs<int>("5") == 5);
    CHECK(rejects([&] { c.parseAs<int>("1"); }));
    CHECK(c.hasCapability("number-capability"));
    CHECK(rejects([&] { c.installFeatures({parent}); }));
    EngineFeature cycle{"cycle"};
    cycle.include(cycle);
    CHECK(rejects([&] { a.installFeatures({cycle}); }));
    CHECK(!a.hasFeature("cycle"));
    EngineFeature recursive{"recursive"};
    recursive.onInstall([&](auto &engine) { engine.install(recursive); });
    CHECK(rejects([&] { a.install(recursive); }));
    CHECK(!a.hasFeature("recursive"));
}

TEST(GenericStabilization, CategoryOperatorOutranksLegacyTextAcrossPhases) {
    auto make = [](int value) {
        auto node = ast::Node::make("Number");
        node->set("value", value);
        return node;
    };
    ParserRegistry parser;
    parser.prefix("expr", "$int", [&](auto &c) { return make(std::stoi(c.advance().text)); });
    parser.postfix("expr", "+", 20, [&](auto &, auto, const auto &) { return make(100); });
    parser.declareDomain<ast::NodePtr>("expr");
    parser.valueInfix("expr", TokenKind{"ADD"}, 10, Associativity::Left,
                      [&](auto &, auto a, const auto &, auto b) -> SemanticValue {
                          return make(std::any_cast<ast::NodePtr>(a)->integer("value") +
                                      std::any_cast<ast::NodePtr>(b)->integer("value"));
                      });
    LexerRegistry lexer;
    lexer.tokenRule("tagged", 0, [](auto remaining) -> std::optional<TokenRuleMatch> {
        if (!remaining.starts_with("+"))
            return {};
        return TokenRuleMatch{1, token::Kind::Symbol, "+", "", "ADD"};
    });
    CHECK((Parser{parser, "expr"}.parse(Lexer{lexer}.tokenize("2+3"))->integer("value") == 5));
}

TEST(GenericStabilization, RegexMaximalMunchFiniteLanguageOracle) {
    auto lexer = emptyLexer();
    lexer.regex("pattern", TokenKind{"PATTERN"}, "(ab|a){1,3}c?");
    lexer.regex("fallback", TokenKind{"FALLBACK"}, ".", -1);
    std::set<std::string> accepted;
    std::vector<std::string> previous{""};
    for (int count = 1; count <= 3; ++count) {
        std::vector<std::string> next;
        for (const auto &prefix : previous)
            for (const auto *suffix : {"a", "ab"}) {
                auto candidate = prefix + suffix;
                accepted.insert(candidate);
                accepted.insert(candidate + "c");
                next.push_back(std::move(candidate));
            }
        previous = std::move(next);
    }
    // Fixed-seed, reproducible corpus; the finite-language oracle is independent
    // of the implementation of the Thompson automaton.
    std::uint32_t seed = 0x4e6f7661;
    for (int trial = 0; trial < 1000; ++trial) {
        std::string input;
        for (int n = 0; n < 8; ++n) {
            seed = seed * 1664525u + 1013904223u;
            input += "abcx"[(seed >> 24) & 3];
        }
        std::size_t longest = 0;
        for (const auto &value : accepted)
            if (input.starts_with(value))
                longest = std::max(longest, value.size());
        const auto tokens = Lexer{lexer}.tokenize(input);
        CHECK(tokens.front().rawText.size() == std::max<std::size_t>(1, longest));
        CHECK(tokens.front().tag == (longest ? "PATTERN" : "FALLBACK"));
    }
}

TEST(GenericStabilization, RecursiveFreshParserSessionIsBounded) {
    ParserRegistry parser;
    parser.setDepthLimit(8);
    parser.declareDomain<int>("recursive");
    auto lexer = calculatorLexer();
    const auto tokens = Lexer{lexer}.tokenize("1");
    parser.valueRule("recursive", TokenKind{"N"},
                     [&](auto &) -> ParseResult { return Parser{parser, "recursive"}.parseValue(tokens); });
    CHECK(diagnosticCode([&] { Parser{parser, "recursive"}.parseValue(tokens); }) == "parser.depth-limit");
}

TEST(GenericFinalization, UnknownStartDomainRollsBack) {
    auto numbers = basicNumbers();
    numbers.grammarContributions().start = "expr";
    EngineController engine{genericOptions("typo")};
    CHECK(rejects([&] { engine.installFeatures({numbers}); }));
    CHECK(!engine.hasFeature("numbers"));
    CHECK(!engine.lexer().hasCategory("N"));
    CHECK(engine.parser().installedGrammar() == nullptr);
    CHECK(engine.diagnostics().hasErrors());
    engine.setStartDomain("expr");
    engine.installFeatures({numbers});
    CHECK(engine.parseAs<int>("42") == 42);
    CHECK(rejects([&] { engine.setStartDomain("typo"); }));
    CHECK(engine.startDomain() == "expr");
}

TEST(GenericFinalization, ManualStartOutsideDeclarativeGrammar) {
    auto numbers = basicNumbers();
    numbers.grammarContributions().start = "expr";
    EngineController engine{genericOptions("manual")};
    engine.parser().declareDomain<int>("manual");
    engine.parser().valueRule("manual", TokenKind{"N"}, [](ParserContext &c) -> ParseResult {
        return std::stoi(c.advance().text) + 1;
    });
    engine.installFeatures({numbers});
    CHECK(engine.parseAs<int>("41") == 42);
    CHECK(engine.parseAs<int>("41", "expr") == 41);
    engine.setStartDomain("expr");
    CHECK(engine.parseAs<int>("42") == 42);
}

TEST(GenericFinalization, DeclaredButEmptyStartIsRejected) {
    auto numbers = basicNumbers();
    numbers.grammarContributions().start = "expr";
    EngineController engine{genericOptions("empty")};
    engine.parser().declareDomain<int>("empty");
    CHECK(rejects([&] { engine.installFeatures({numbers}); }));
    CHECK(!engine.hasFeature("numbers"));
}

TEST(GenericFinalization, IndependentNullableEntry) {
    auto grammar = calculatorGrammar();
    grammar.domain<int>("optional");
    grammar.productions.push_back({"nothing", "optional", {}, [](const Captures &) { return 7; }});
    ParserRegistry parser;
    grammar.install(parser);
    CHECK((Parser{parser, "optional"}.parseAs<int>({}) == 7));
    auto lexer = calculatorLexer();
    CHECK((Parser{parser, "expr"}.parseAs<int>(Lexer{lexer}.tokenize("42")) == 42));
}

TEST(GenericFinalization, GrammarRejectsInvalidMetadata) {
    auto grammar = calculatorGrammar();
    ParserRegistry parser;
    grammar.productions[0].op = static_cast<Production::Operator>(100);
    CHECK(rejects([&] { grammar.install(parser); }));
    grammar = calculatorGrammar();
    grammar.productions[1].associativity = static_cast<Associativity>(100);
    CHECK(rejects([&] { grammar.install(parser); }));
    grammar = calculatorGrammar();
    grammar.productions[0].symbols[0].form = static_cast<GrammarSymbol::Form>(100);
    CHECK(rejects([&] { grammar.install(parser); }));
    grammar = calculatorGrammar();
    grammar.terminals.insert("");
    CHECK(rejects([&] { grammar.install(parser); }));
    CHECK(parser.installedGrammar() == nullptr);
}

TEST(GenericFinalization, RegexSuffixCachePreservesLongestMatch) {
    auto lexer = emptyLexer();
    lexer.regex("long", TokenKind{"LONG"}, "a*b|a{2,4}");
    lexer.literal("a", TokenKind{"A"}, "a");
    lexer.literal("c", TokenKind{"C"}, "c");
    const std::string source = std::string(1001, 'a') + "c" + std::string(400, 'a') + "b";
    const auto tokens = Lexer{lexer}.tokenize(source);
    CHECK(tokens.size() == 254);
    for (std::size_t i = 0; i < 250; ++i) {
        CHECK(tokens[i].tag == "LONG");
        CHECK(tokens[i].text == "aaaa");
    }
    CHECK(tokens[250].tag == "A");
    CHECK(tokens[251].tag == "C");
    CHECK(tokens[252].tag == "LONG");
    CHECK(tokens[252].text == std::string(400, 'a') + "b");
    CHECK(Lexer{lexer}.tokenize("ab").front().text == "ab");
}

TEST(GenericFinalization, FailedLookaheadWithModeChanges) {
    auto lexer = emptyLexer();
    lexer.mode("OTHER");
    lexer.regex("long", TokenKind{"LONG"}, "a*b");
    lexer.literal("a", TokenKind{"A"}, "a");
    lexer.skipLiteral("enter", "[");
    lexer.setMode("enter", "DEFAULT", ModeTransition::Push, "OTHER");
    lexer.skipLiteral("leave", "]");
    lexer.setMode("leave", "OTHER", ModeTransition::Pop);
    lexer.regex("other", TokenKind{"OTHER"}, "a+");
    lexer.setMode("other", "OTHER");
    auto tokens = Lexer{lexer}.tokenize(std::string(1000, 'a') + "[aaa]ab");
    CHECK(tokens.size() == 1003);
    CHECK(tokens[999].tag == "A");
    CHECK(tokens[1000].tag == "OTHER");
    CHECK(tokens[1000].text == "aaa");
    CHECK(tokens[1001].tag == "LONG");
    CHECK(tokens[1001].text == "ab");
}

TEST(GenericFinalization, StructuredDirectInstallationIsTransactional) {
    const auto numbers = basicNumbers();
    const auto addition = binaryFeature(numbers, "addition", "ADD", "+", 1);
    EngineController engine{genericOptions()};
    addition.install(engine);
    CHECK(engine.hasFeature("numbers"));
    CHECK(engine.hasFeature("addition"));
    CHECK(engine.parseAs<int>("20+22") == 42);
    addition.install(engine);
    EngineFeature invalid{"invalid"};
    invalid.lexicalContributions().regex("bad", TokenKind{"BAD"}, "a*");
    CHECK(rejects([&] { invalid.install(engine); }));
    CHECK(!engine.hasFeature("invalid"));
    CHECK(engine.parseAs<int>("20+22") == 42);
}

TEST(GenericFinalization, InstallationOwnsRootDefinitions) {
    EngineController engine;
    std::vector<EngineFeature> roots;
    EngineFeature first{"first"}, second{"second"};
    first.onInstall([&](auto &) { roots.clear(); });
    second.provides("second-capability");
    roots.push_back(first);
    roots.push_back(second);
    engine.installFeatures(roots);
    CHECK(roots.empty());
    CHECK(engine.hasFeature("first"));
    CHECK(engine.hasFeature("second"));
    CHECK(engine.hasCapability("second-capability"));
}

TEST(GenericFinalization, LegacyInstallationFreezesDefinition) {
    EngineController engine;
    EngineFeature feature{"mutable"};
    int calls = 0;
    feature.onInstall([&](auto &) {
        ++calls;
        feature.onInstall([&](auto &) { calls += 100; });
    });
    feature.onInstall([&](auto &) { ++calls; });
    engine.install(feature);
    CHECK(calls == 2);
    CHECK(engine.hasFeature("mutable"));
    CHECK(rejects([&] { engine.installFeatures({feature}); }));
    CHECK(calls == 2);
}

TEST(GenericFinalization, SkippedCategoryDoesNotSatisfyGrammar) {
    auto numbers = basicNumbers();
    auto &lexer = numbers.lexicalContributions();
    auto rule = lexer.tokenRules().front();
    rule.disposition = MatchDisposition::Skip;
    lexer.replaceRule("integer", rule);
    EngineController engine{genericOptions()};
    CHECK(!lexer.hasCategory("N"));
    CHECK(rejects([&] { engine.installFeatures({numbers}); }));
    CHECK(!engine.hasFeature("numbers"));
}

TEST(GenericFinalization, TokenStreamRejectsInvalidKindAndNonemptyEofSpan) {
    auto lexer = calculatorLexer();
    ParserRegistry parser;
    calculatorGrammar().install(parser);
    auto tokens = Lexer{lexer}.tokenize("42");
    tokens.front().kind = static_cast<token::Kind>(100);
    CHECK(diagnosticCode([&] { Parser{parser, "expr"}.parseValue(tokens); }) == "parser.invalid-stream");
    tokens = Lexer{lexer}.tokenize("42");
    ++tokens.back().span.end.offset;
    CHECK(diagnosticCode([&] { Parser{parser, "expr"}.parseValue(tokens); }) == "parser.invalid-stream");
}

TEST(GenericFinalization, RegexSuffixCacheWithEpsilonCycles) {
    auto lexer = emptyLexer();
    lexer.regex("long", TokenKind{"LONG"}, "(a?)*b|a{2,4}");
    lexer.literal("a", TokenKind{"A"}, "a");
    lexer.literal("c", TokenKind{"C"}, "c");
    auto tokens = Lexer{lexer}.tokenize(std::string(1000, 'a') + "c" + std::string(300, 'a') + "b");
    CHECK(tokens.size() == 253);
    for (std::size_t i = 0; i < 250; ++i)
        CHECK(tokens[i].text == "aaaa");
    CHECK(tokens[250].text == "c");
    CHECK(tokens[251].text == std::string(300, 'a') + "b");
}

TEST(GenericFinalization, LongGrammarAndNonconsumingCycle) {
    Grammar grammar;
    grammar.start = "d0";
    grammar.terminals.insert("N");
    constexpr int count = 256;
    for (int i = 0; i < count; ++i) {
        const auto name = "d" + std::to_string(i);
        grammar.domain<int>(name);
        if (i + 1 == count) {
            grammar.productions.push_back({name, name, {GrammarSymbol::terminal("N")},
                                           [](const Captures &) { return 42; }});
        } else {
            grammar.productions.push_back({name, name,
                                           {GrammarSymbol::nonterminal("d" + std::to_string(i + 1), "value")},
                                           [](const Captures &c) { return c.at("value"); }});
        }
    }
    ParserRegistry parser;
    parser.setDepthLimit(512);
    grammar.install(parser);
    auto lexer = calculatorLexer();
    CHECK((Parser{parser, "d0"}.parseAs<int>(Lexer{lexer}.tokenize("1")) == 42));
    grammar.productions.back().symbols = {GrammarSymbol::nonterminal("d0")};
    CHECK(rejects([&] { grammar.replaceIn(parser); }));
    CHECK((Parser{parser, "d0"}.parseAs<int>(Lexer{lexer}.tokenize("1")) == 42));
}

TEST(GenericFinalization, NativeInstallerCannotBypassGrammarValidation) {
    EngineController engine{genericOptions()};
    EngineFeature invalid{"invalid-native"};
    invalid.onInstall([](auto &target) { calculatorGrammar().install(target.parser()); });
    CHECK(rejects([&] { engine.install(invalid); }));
    CHECK(engine.parser().installedGrammar() == nullptr);
    CHECK(!engine.hasFeature("invalid-native"));
    CHECK(engine.diagnostics().hasErrors());
}

TEST(GenericFinalization, NativeGrammarInstallationConfiguresEntry) {
    EngineController engine{genericOptions("")};
    EngineFeature calculator{"native-calculator"};
    calculator.onInstall([](auto &target) {
        target.lexer().install(calculatorLexer());
        calculatorGrammar().install(target.parser());
    });
    engine.install(calculator);
    CHECK(engine.startDomain() == "expr");
    CHECK(engine.parseAs<int>("2+10*4") == 42);
}

TEST(GenericFinalization, RegexSuffixCacheAgainstIndependentOracle) {
    auto lexer = emptyLexer();
    lexer.regex("pattern", TokenKind{"PATTERN"}, "a*(bc|d[ef])|a{2,4}");
    lexer.regex("fallback", TokenKind{"FALLBACK"}, ".", -1);
    // Long initial failing lookahead activates the suffix cache. The oracle
    // uses direct string operations, not the NFA or another regex engine.
    std::uint32_t seed = 0x4e6f7661;
    for (int trial = 0; trial < 48; ++trial) {
        std::string source(300 + trial, 'a');
        source += 'x';
        for (int i = 0; i < 180; ++i) {
            seed = seed * 1664525u + 1013904223u;
            source += "aaabcdefx"[(seed >> 24) % 9];
        }
        const auto tokens = Lexer{lexer}.tokenize(source);
        std::size_t offset = 0;
        for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
            const std::string_view remaining{source.data() + offset, source.size() - offset};
            std::size_t run = 0;
            while (run < remaining.size() && remaining[run] == 'a')
                ++run;
            std::size_t longest = run >= 2 ? std::min<std::size_t>(run, 4) : 0;
            const auto tail = remaining.substr(run);
            if (tail.starts_with("bc") || tail.starts_with("de") || tail.starts_with("df"))
                longest = std::max(longest, run + 2);
            const auto expected = std::max<std::size_t>(longest, 1);
            CHECK(tokens[i].tag == (longest ? "PATTERN" : "FALLBACK"));
            CHECK(tokens[i].rawText == remaining.substr(0, expected));
            CHECK(tokens[i].span.begin.offset == offset);
            offset += expected;
        }
        CHECK(offset == source.size());
    }
}

TEST(GenericFinalization, LongFailedLookaheadStress) {
    auto lexer = emptyLexer();
    lexer.regex("missing-terminator", TokenKind{"LONG"}, "a*b");
    lexer.literal("single", TokenKind{"A"}, "a");
    const std::string source(20000, 'a');
    const auto tokens = Lexer{lexer}.tokenize(source);
    CHECK(tokens.size() == source.size() + 1);
    for (std::size_t i = 0; i < source.size(); ++i) {
        CHECK(tokens[i].tag == "A");
        CHECK(tokens[i].span.begin.offset == i);
    }
    CHECK(tokens.back().span.begin.offset == source.size());
}
