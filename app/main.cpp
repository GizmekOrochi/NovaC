// Generic syntax demonstrations
namespace generic_demo {

using novac::controllers::EngineControllerOptions;
using novac::controllers::EngineFeature;
using novac::controllers::PreprocessMode;
using novac::ids::TokenKind;
using novac::lexer::Lexer;
using novac::lexer::LexerDefaults;
using novac::lexer::LexerRegistry;
using novac::lexer::ModeTransition;
using novac::lexer::SelectionPolicy;
using novac::lexer::TokenRuleMatch;
using novac::parser::Associativity;
using novac::parser::Captures;
using novac::parser::GrammarSymbol;
using novac::parser::ParseResult;
using novac::parser::Parser;
using novac::parser::ParserContext;
using novac::parser::ParserRegistry;
using novac::parser::Production;
using novac::parser::SemanticValue;
using novac::token::Token;

namespace {

// Keep demo checks enabled in release builds as well.
void require(bool condition, std::string_view message) {
    if (!condition)
        throw std::runtime_error(std::string(message));
}

LexerRegistry emptyLexer() {
    return LexerRegistry{
        novac::registry::DuplicatePolicy::Error,
        LexerDefaults::Empty,
        SelectionPolicy::LongestMatch
    };
}

EngineControllerOptions engineOptions(std::string domain) {
    return {
        .duplicatePolicy = novac::registry::DuplicatePolicy::Error,
        .startDomain = std::move(domain),
        .lexerDefaults = LexerDefaults::Empty,
        .selectionPolicy = SelectionPolicy::LongestMatch,
        .preprocessMode = PreprocessMode::Disabled
    };
}

// Lexical rules, fragments, custom recognizers and modes.
void lexicalDemo() {
    auto rules{emptyLexer()};

    rules.pattern("LETTER", "[a-z]");
    rules.regex("name", TokenKind{"NAME"}, "{LETTER}+");
    rules.literal("keyword", TokenKind{"IF"}, "if", 1);
    rules.skipRegex("spaces", "[ \\t\\n]+");

    rules.recognize("hex", TokenKind{"HEX"}, [](std::string_view input) -> std::optional<TokenRuleMatch> {
        if (!input.starts_with("0x"))
            return std::nullopt;

        std::size_t length{2};
        while (length < input.size() && std::isxdigit(static_cast<unsigned char>(input[length])))
            ++length;

        if (length == 2)
            return std::nullopt;

        return TokenRuleMatch{length};
    });

    // Quotes change lexical mode without emitting tokens.
    rules.mode("STRING");
    rules.skipLiteral("open", "\"");
    rules.setMode("open", "DEFAULT", ModeTransition::Push, "STRING");
    rules.regex("content", TokenKind{"TEXT"}, "[^\"]+");
    rules.setMode("content", "STRING");
    rules.skipLiteral("close", "\"");
    rules.setMode("close", "STRING", ModeTransition::Pop);
    const auto tokens{Lexer{rules}.tokenize("if name 0x2a \"hello\"")};
    require(tokens.size() == 5 && tokens[0].tag == "IF" && tokens[3].rawText == "hello",
            "Unexpected lexical demo result");
    std::cout << "A: ";
    for (const auto& token : tokens) {
        if (token.kind != novac::token::Kind::End)
            std::cout << token.tag << '=' << token.rawText << ' ';
    }
    std::cout << '\n';
}
// Calculator features contribute to the same expression domain.
EngineFeature numbersFeature() {
    EngineFeature feature{"Numbers"};
    feature.lexicalContributions().regex("integer", TokenKind{"N"}, "[0-9]+");

    auto& grammar{feature.grammarContributions()};
    grammar.domain<int>("expression");
    grammar.terminals.insert("N");
    grammar.productions.push_back({
        .id = "integer",
        .domain = "expression",
        .symbols = {GrammarSymbol::terminal("N", "number")},
        .action = [](const Captures& captures) {
            return std::stoi(std::any_cast<const Token&>(captures.at("number")).text);
        }
    });
    return feature;
}

EngineFeature operationFeature(const EngineFeature& numbers, std::string name, std::string symbol, int precedence, std::function<int(int, int)> operation) {
    EngineFeature feature{name};
    feature.include(numbers);
    feature.lexicalContributions().literal(name, TokenKind{name}, symbol);

    auto& grammar{feature.grammarContributions()};
    grammar.terminals.insert(name);
    grammar.productions.push_back({
        .id = name,
        .domain = "expression",
        .symbols = {
            GrammarSymbol::nonterminal("expression", "left"),
            GrammarSymbol::terminal(name),
            GrammarSymbol::nonterminal("expression", "right")
        },
        .action = [operation = std::move(operation)](const Captures& captures) {
            return operation(std::any_cast<int>(captures.at("left")),
                             std::any_cast<int>(captures.at("right")));
        },
        .op = Production::Operator::Infix,
        .precedence = precedence,
        .associativity = Associativity::Left
    });
    return feature;
}

EngineFeature groupingFeature() {
    EngineFeature feature{"Syntax"};
    auto& lexer{feature.lexicalContributions()};
    lexer.skipRegex("space", "[ \\n\\t]+");
    lexer.literal("left", TokenKind{"LP"}, "(");
    lexer.literal("right", TokenKind{"RP"}, ")");

    auto& grammar{feature.grammarContributions()};
    grammar.terminals = {"LP", "RP"};
    grammar.productions.push_back({
        .id = "group",
        .domain = "expression",
        .symbols = {
            GrammarSymbol::terminal("LP"),
            GrammarSymbol::nonterminal("expression", "inner"),
            GrammarSymbol::terminal("RP")
        },
        .action = [](const Captures& captures) {
            return captures.at("inner");
        }
    });
    return feature;
}

void calculatorAndFeatures() {
    const auto numbers{numbersFeature()};
    const auto addition{operationFeature(numbers, "ADD", "+", 10, std::plus<int>{})};
    const auto multiplication{operationFeature(numbers, "MUL", "*", 20, std::multiplies<int>{})};
    const auto grouping{groupingFeature()};

    Engine calculator{engineOptions("expression")};
    calculator.installFeatures({addition, multiplication, grouping});
    const int result{calculator.parseAs<int>("2 + 10 * 4")};
    require(calculator.hasFeature("Numbers"), "Missing shared Numbers dependency");
    require(result == 42 && calculator.parseAs<int>("(2 + 10) * 4") == 48, "Incorrect calculator precedence");
    std::cout << "B: " << result << '\n';

    // Shared dependencies must work across separate installations.
    Engine progressive{engineOptions("expression")};
    progressive.installFeatures({numbers});
    progressive.installFeatures({addition});
    progressive.installFeatures({multiplication});
    progressive.installFeatures({grouping});
    require(progressive.parseAs<int>("(2 + 10) * 4") == 48,
            "Progressive feature installation failed");

    // Change the spelling while preserving the inherited token category.
    auto wordAddition{addition.derived("WordAddition")};
    auto& lexer{wordAddition.lexicalContributions()};
    auto replacement{lexer.tokenRules().front()};
    replacement.expression = "plus";
    lexer.replaceRule("ADD", replacement);

    Engine wordCalculator{engineOptions("expression")};
    wordCalculator.installFeatures({wordAddition, multiplication, grouping});
    require(wordCalculator.parseAs<int>("2 plus 10 * 4") == 42 && calculator.parseAs<int>("2 + 10 * 4") == 42, "Derived feature changed its parent");

    EngineFeature invalid{"Invalid"};
    invalid.lexicalContributions().regex("bad", TokenKind{"BAD"}, "x*");
    bool rejected{false};
    try {
        wordCalculator.installFeatures({invalid});
    } catch (const std::exception&) {
        rejected = true;
    }
    require(rejected && !wordCalculator.hasFeature("Invalid") && wordCalculator.diagnostics().hasErrors(),
            "Invalid feature installation was not rolled back");
    require(wordCalculator.parseAs<int>("2 plus 10 * 4") == 42,
            "Rollback damaged existing features");
    std::cout << "E: feature diamond, inherited token category, independent engines and rollback OK\n";
}

// A parser can return a collection directly instead of an AST.
void dataDemo() {
    auto lexer{emptyLexer()};
    lexer.regex("number", TokenKind{"N"}, "[0-9]+");
    lexer.skipRegex("separators", "[ ,\\n]+");

    ParserRegistry parser;
    parser.declareDomain<int>("integer");
    parser.valueRule("integer", TokenKind{"N"}, [](ParserContext& context) -> ParseResult {
        return std::stoi(context.advance().text);
    });
    parser.declareDomain<std::vector<int>>("row");
    parser.valueFallback("row", [](ParserContext& context) -> ParseResult {
        std::vector<int> row;
        while (!context.end())
            row.push_back(context.parseAs<int>("integer"));
        return row;
    });

    const auto row{Parser{parser, "row"}.parseAs<std::vector<int>>(Lexer{lexer}.tokenize("10,20,30"))};
    require(row == std::vector<int>{10, 20, 30}, "Unexpected data parser result");
    std::cout << "C: " << row.size() << " integers, last=" << row.back() << '\n';
}

// AST-free guest language. The parser builds owned closures; execution uses
// an independent integer environment with one global scope.
namespace guest {

using State = std::unordered_map<std::string, int>;
using Expression = std::function<int(State&)>;
using Statement = std::function<void(State&)>;

int checkedAdd(int left, int right) {
    if ((right > 0 && left > std::numeric_limits<int>::max() - right) ||
        (right < 0 && left < std::numeric_limits<int>::min() - right))
        throw std::overflow_error("guest integer overflow");
    return left + right;
}

Statement sequence(std::vector<Statement> statements) {
    return [statements = std::move(statements)](State& state) {
        for (const auto& statement : statements)
            statement(state);
    };
}

LexerRegistry makeLexer() {
    auto lexer{emptyLexer()};
    lexer.literal("set", TokenKind{"SET"}, "set");
    lexer.literal("while", TokenKind{"WHILE"}, "while");
    lexer.literal("if", TokenKind{"IF"}, "if");
    lexer.literal("else", TokenKind{"ELSE"}, "else");

    lexer.literal("lt", TokenKind{"LT"}, "<");
    lexer.literal("plus", TokenKind{"PLUS"}, "+");
    lexer.literal("assign", TokenKind{"ASSIGN"}, "=");
    lexer.literal("left-brace", TokenKind{"LB"}, "{");
    lexer.literal("right-brace", TokenKind{"RB"}, "}");
    lexer.literal("left-paren", TokenKind{"LP"}, "(");
    lexer.literal("right-paren", TokenKind{"RP"}, ")");
    lexer.literal("semicolon", TokenKind{"SEMI"}, ";");

    lexer.regex("id", TokenKind{"ID"}, "[a-z][a-z0-9_]*");
    lexer.regex("num", TokenKind{"N"}, "[0-9]+");

    lexer.skipRegex("ws", "[ \\t\\r\\n]+");
    lexer.skipRegex("line-comment", "//[^\\r\\n]*");

    return lexer;
}

void installExpressions(ParserRegistry& parser) {
    parser.declareDomain<Expression>("expr");

    parser.valuePrefix("expr", TokenKind{"N"}, [](ParserContext& context) -> ParseResult {
        const int number{std::stoi(context.advance().text)};
        return Expression{[number](State&) { return number; }};
    });

    parser.valuePrefix("expr", TokenKind{"ID"}, [](ParserContext& context) -> ParseResult {
        auto name{context.advance().text};
        return Expression{[name = std::move(name)](State& state) {
            return state.at(name);
        }};
    });

    parser.valuePrefix("expr", TokenKind{"LP"}, [](ParserContext& context) -> ParseResult {
        context.advance();
        auto expression{context.parseAs<Expression>("expr")};
        context.consumeKind(TokenKind{"RP"});
        return expression;
    });

    parser.valueInfix("expr", TokenKind{"LT"}, 5, Associativity::None,
        [](ParserContext&, SemanticValue lhs, const Token&, SemanticValue rhs) -> SemanticValue {
            auto left{std::any_cast<Expression>(std::move(lhs))};
            auto right{std::any_cast<Expression>(std::move(rhs))};
            return Expression{[left = std::move(left), right = std::move(right)](State& state) {
                const int a{left(state)};
                const int b{right(state)};
                return static_cast<int>(a < b);
            }};
        });

    parser.valueInfix("expr", TokenKind{"PLUS"}, 10, Associativity::Left,
        [](ParserContext&, SemanticValue lhs, const Token&, SemanticValue rhs) -> SemanticValue {
            auto left{std::any_cast<Expression>(std::move(lhs))};
            auto right{std::any_cast<Expression>(std::move(rhs))};
            return Expression{[left = std::move(left), right = std::move(right)](State& state) {
                const int a{left(state)};
                const int b{right(state)};
                return checkedAdd(a, b);
            }};
        });
}

void installVariables(ParserRegistry& parser) {
    parser.valueRule("statement", TokenKind{"SET"}, [](ParserContext& context) -> ParseResult {
        context.advance();
        auto name{context.consumeKind(TokenKind{"ID"}).text};
        context.consumeKind(TokenKind{"ASSIGN"});
        auto value{context.parseAs<Expression>("expr")};
        context.consumeKind(TokenKind{"SEMI"});

        return Statement{[name = std::move(name), value = std::move(value)](State& state) {
            const int initial{value(state)};
            if (!state.emplace(name, initial).second)
                throw std::runtime_error("guest variable already declared: " + name);
        }};
    });

    parser.valueRule("statement", TokenKind{"ID"}, [](ParserContext& context) -> ParseResult {
        auto name{context.advance().text};
        context.consumeKind(TokenKind{"ASSIGN"});
        auto value{context.parseAs<Expression>("expr")};
        context.consumeKind(TokenKind{"SEMI"});

        return Statement{[name = std::move(name), value = std::move(value)](State& state) {
            state.at(name) = value(state);
        }};
    });
}

Expression parseCondition(ParserContext& context) {
    context.consumeKind(TokenKind{"LP"});
    auto condition{context.parseAs<Expression>("expr")};
    context.consumeKind(TokenKind{"RP"});
    return condition;
}

void installControlFlow(ParserRegistry& parser) {
    parser.valueRule("statement", TokenKind{"WHILE"}, [](ParserContext& context) -> ParseResult {
        context.advance();
        auto condition{parseCondition(context)};
        auto body{context.parseAs<Statement>("block")};

        // Re-evaluate the condition for each iteration.
        return Statement{[condition = std::move(condition), body = std::move(body)](State& state) {
            while (condition(state))
                body(state);
        }};
    });

    parser.valueRule("statement", TokenKind{"IF"}, [](ParserContext& context) -> ParseResult {
        context.advance();
        auto condition{parseCondition(context)};
        auto thenBranch{context.parseAs<Statement>("block")};
        Statement elseBranch{[](State&) {}};

        if (context.checkKind(TokenKind{"ELSE"})) {
            context.advance();
            elseBranch = context.parseAs<Statement>("block");
        }

        return Statement{[condition = std::move(condition), thenBranch = std::move(thenBranch), elseBranch = std::move(elseBranch)](State& state) {
            if (condition(state))
                thenBranch(state);
            else
                elseBranch(state);
        }};
    });
}

void installBlocks(ParserRegistry& parser) {
    parser.declareDomain<Statement>("block");
    parser.valueRule("statement", TokenKind{"LB"}, [](ParserContext& context) -> ParseResult {
        return context.parseAs<Statement>("block");
    });

    parser.valueRule("block", TokenKind{"LB"}, [](ParserContext& context) -> ParseResult {
        context.advance();
        std::vector<Statement> statements;
        while (!context.end() && !context.checkKind(TokenKind{"RB"}))
            statements.push_back(context.parseAs<Statement>("statement"));
        context.consumeKind(TokenKind{"RB"});
        return sequence(std::move(statements));
    });
}

ParserRegistry makeParser() {
    ParserRegistry parser;
    installExpressions(parser);
    parser.declareDomain<Statement>("statement");
    installVariables(parser);
    installBlocks(parser);
    installControlFlow(parser);

    // The empty program can succeed without consuming a token.
    parser.declareDomain<Statement>("program");
    parser.valueRule("program", TokenKind{"$end"}, [](ParserContext&) -> ParseResult { return sequence({}); }, true);
    parser.valueFallback("program", [](ParserContext& context) -> ParseResult {
        std::vector<Statement> statements;
        while (!context.end())
            statements.push_back(context.parseAs<Statement>("statement"));
        return sequence(std::move(statements));
    });
    return parser;
}

std::string readSource(const std::string& path) {
    std::ifstream input{path, std::ios::binary};
    if (!input)
        throw std::runtime_error("Cannot open source: " + path);
    std::string text((std::istreambuf_iterator<char>(input)), {});
    if (input.bad())
        throw std::runtime_error("Cannot read source: " + path);
    return text;
}

void verifyParsing(Lexer& lexer, const Parser& parser) {
    State untouched;
    for (const auto* invalid : {"set x = 0; x = ;", "set x = 0; while (x < 3) { x = x + 1;"}) {
        bool rejected{false};
        try {
            parser.parseAs<Statement>(lexer.tokenize(invalid))(untouched);
        } catch (const novac::diagnostics::DiagnosticException&) {
            rejected = true;
        }
        require(rejected && untouched.empty(), "Invalid program executed before parsing completed");
    }
    parser.parseAs<Statement>(lexer.tokenize(""))(untouched);
    require(untouched.empty(), "Empty program changed state");
}

Statement parseProgram(const std::string& path, bool selfTest) {
    const auto sourceText{readSource(path)};
    const auto lexicalRules{makeLexer()};
    const auto syntaxRules{makeParser()};
    Lexer lexer{lexicalRules};
    const Parser parser{syntaxRules, "program"};
    auto program{parser.parseAs<Statement>(lexer.tokenize(sourceText, path))};
    if (selfTest)
        verifyParsing(lexer, parser);

    // The returned closures own their data, so the registries can be destroyed.
    return program;
}

} // namespace guest

void runProgram(const std::string& path, bool selfTest) {
    const auto program{guest::parseProgram(path, selfTest)};
    guest::State state;
    program(state);
    if (selfTest) {
        guest::State second;
        program(second);
        require(state.at("x") == 5 && state.at("total") == 42 && state == second, "Unexpected generic demo result");
        std::cout << "D: x=5, total=42; blocks, branches, loop, parse-before-execute and independent executions OK\n";
        return;
    }
    const std::map<std::string, int> ordered(state.begin(), state.end());
    for (const auto& [name, value] : ordered)
        std::cout << name << " = " << value << '\n';
}

} // namespace

void runAll(const std::string& path) {
    lexicalDemo();
    calculatorAndFeatures();
    dataDemo();
    runProgram(path, true);
}

void run(const std::string& path) {
    runProgram(path, false);
}

} // namespace generic_demo

// Lexer benchmark.
namespace benchmark_demo {
using novac::ids::TokenKind;
using novac::lexer::Lexer;
using novac::lexer::LexerRegistry;
using novac::lexer::LexerDefaults;
using novac::lexer::SelectionPolicy;

namespace {
LexerRegistry emptyRegistry() {
    return LexerRegistry{
        novac::registry::DuplicatePolicy::Error,
        LexerDefaults::Empty,
        SelectionPolicy::LongestMatch
    };
}

// Validate outside the timed interval: the benchmark measures scanning, not compilation.
void measure(const std::string& name, const LexerRegistry& registry, const std::string& source, std::size_t expectedTokens) {
    registry.validate();
    Lexer lexer{registry};
    std::vector<double> samples;
    constexpr int repetitions{7};
    samples.reserve(repetitions);

    for (int repetition{}; repetition < repetitions; ++repetition) {
        const auto start = std::chrono::steady_clock::now();
        const auto tokens = lexer.tokenize(source);
        const auto stop = std::chrono::steady_clock::now();
        if (tokens.size() != expectedTokens || tokens.back().span.begin.offset != source.size())
            throw std::runtime_error("Unexpected benchmark result: " + name);
        samples.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
    }
    std::sort(samples.begin(), samples.end());
    std::cout << name << '\t' << source.size() << '\t' << samples[samples.size() / 2] << " ms\n";
}
} // namespace

void run() {
    auto large{emptyRegistry()};
    large.regex("long", TokenKind{"LONG"}, "a+|b{1000}");
    measure("sparse NFA, long token", large, std::string(200000, 'a'), 2);

    auto words{emptyRegistry()};
    words.regex("word", TokenKind{"WORD"}, "[a-z]+");
    words.literal("if", TokenKind{"IF"}, "if");
    words.skipRegex("spaces", "[ ]+");
    std::string text;
    text.reserve(70000);
    for (int n{}; n < 10000; ++n)
        text += "if ifx ";
    measure("many short tokens", words, text, 20001);

    auto retry{emptyRegistry()};
    retry.regex("missing terminator", TokenKind{"LONG"}, "a*b");
    retry.literal("single", TokenKind{"A"}, "a");
    for (const std::size_t length : {1000u, 2000u, 10000u, 20000u})
        measure("failed lookahead, N=" + std::to_string(length), retry, std::string(length, 'a'), length + 1);
}

} // namespace benchmark_demo

int main(int argc, char** argv) {
    try {
        const std::string_view argument{argc > 1 ? argv[1] : ""};

        if (argc == 2 && argument == "--lexer-benchmark") {
            benchmark_demo::run();
            return 0;
        }
        if (argc == 3 && argument == "--generic-demo") {
            generic_demo::runAll(argv[2]);
            return 0;
        }
        if (argc == 3 && argument == "--legacy") {
            return runLegacy(argv[2]);
        }
        if (argc == 2 && !argument.starts_with("--")) {
            generic_demo::run(argv[1]);
            return 0;
        }
        std::cerr << "Usage: novac <source.nc>\n"
                  << "       novac --generic-demo <source.nc>\n"
                  << "       novac --legacy <source.nc>\n"
                  << "       novac --lexer-benchmark\n";
        return 2;
    } catch (const std::exception& ex) {
        std::cerr << "NovaC: " << ex.what() << '\n';
        return 1;
    }
}